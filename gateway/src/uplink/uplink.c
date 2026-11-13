/* See uplink.h. */

#include "uplink.h"

#include <zephyr/dfu/mcuboot.h>
#include <zephyr/logging/log.h>
#include <net/fota_download.h>
#include <memfault/core/data_packetizer.h>
#include <memfault/core/platform/core.h>
#include <memfault/metrics/connectivity.h>
#include <memfault/metrics/metrics.h>
#include <memfault/ports/zephyr/fota.h>
#include <memfault/ports/zephyr/http.h>

#include "mflt_identity.h"
#include "relay.h"
#include "../time_sync.h"
#include "../xiao/xiao.h"
#include "../xiao/xiao_ota.h"

LOG_MODULE_REGISTER(uplink, LOG_LEVEL_INF);

#define RETRY_MIN_SECS 30
#define RETRY_MAX_SECS 600
#define FIRST_TICK_DELAY K_SECONDS(60)

K_THREAD_STACK_DEFINE(uplink_stack, CONFIG_GATEWAY_UPLINK_STACK_SIZE);
static struct k_work_q uplink_q;

static atomic_t online;
static atomic_t gateway_fota_active;
static bool came_online_before;
static bool image_confirmed;
static uint32_t retry_secs = RETRY_MIN_SECS;

static void drain_fn(struct k_work *work);
static void retry_fn(struct k_work *work);
static void tick_fn(struct k_work *work);
static void online_fn(struct k_work *work);
static void gateway_fota_reboot_fn(struct k_work *work);

static K_WORK_DEFINE(drain_work, drain_fn);
static K_WORK_DELAYABLE_DEFINE(retry_work, retry_fn);
static K_WORK_DELAYABLE_DEFINE(tick_work, tick_fn);
static K_WORK_DEFINE(online_work, online_fn);
static K_WORK_DEFINE(gateway_fota_reboot_work, gateway_fota_reboot_fn);

/* ---- Public ---- */

k_tid_t uplink_thread(void)
{
	return k_work_queue_thread_get(&uplink_q);
}

void uplink_submit(struct k_work *work)
{
	k_work_submit_to_queue(&uplink_q, work);
}

void uplink_schedule(struct k_work_delayable *work, k_timeout_t delay)
{
	k_work_reschedule_for_queue(&uplink_q, work, delay);
}

void uplink_kick(void)
{
	uplink_submit(&drain_work);
}

bool uplink_online(void)
{
	return atomic_get(&online);
}

void uplink_set_online(bool is_online)
{
	atomic_set(&online, is_online);
	if (is_online) {
		uplink_submit(&online_work);
	}
}

bool uplink_gateway_fota_active(void)
{
	return atomic_get(&gateway_fota_active);
}

void uplink_init(void)
{
	const struct k_work_queue_config cfg = {.name = "uplink"};

	k_work_queue_start(&uplink_q, uplink_stack, K_THREAD_STACK_SIZEOF(uplink_stack),
			   CONFIG_GATEWAY_UPLINK_PRIORITY, &cfg);
	mflt_identity_init();
}

/* ---- Drain: one upload round ---- */

/* After an update MCUboot runs the gateway's new image in test mode. Mark it
 * good once it has reached nRF Cloud, so an image that can't get back online
 * (and so could never be fixed by another update) is reverted on the next
 * reset.
 */
static void confirm_image_once(void)
{
	if (image_confirmed) {
		return;
	}
	image_confirmed = true;

	if (!boot_is_img_confirmed()) {
		int err = boot_write_img_confirmed();

		LOG_INF("Gateway image confirm: %d", err);
	}
}

/* The gateway's own data: no XIAO identity is active here. */
static int upload_gateway(sMemfaultHttpContext *ctx)
{
	if (!memfault_packetizer_data_available()) {
		return 0;
	}

	int rv = memfault_zephyr_port_http_upload_sdk_data(ctx);

	if (rv == 0) {
		memfault_metrics_connectivity_record_memfault_sync_success();
	} else {
		memfault_metrics_connectivity_record_memfault_sync_failure();
	}
	return rv;
}

/* Also resumes any XIAO whose stream was paused and has room again. */
static bool anything_to_upload(void)
{
	bool any = memfault_packetizer_data_available();
	struct xiao *dev;
	int pos = -1;

	while ((dev = xiao_pin_next(&pos)) != NULL) {
		any |= relay_has_data(dev);
		relay_update_flow(dev);
		xiao_unpin(dev);
	}
	return any;
}

static void drain_fn(struct k_work *work)
{
	sMemfaultHttpContext ctx = {.sock_fd = -1};
	bool more = false;
	bool failed = false;
	struct xiao *dev;
	int pos = -1;

	if (!uplink_online()) {
		return; /* online_fn drains again when Wi-Fi is back */
	}
	if (!anything_to_upload()) {
		return; /* don't open a TLS connection for nothing */
	}

	if (memfault_zephyr_port_http_open_socket(&ctx) != 0) {
		failed = true;
		goto done;
	}

	if (upload_gateway(&ctx) != 0) {
		failed = true;
		goto done;
	}
	confirm_image_once();

	/* One turn per XIAO; relay_upload() switches identity per XIAO */
	while ((dev = xiao_pin_next(&pos)) != NULL) {
		int rv = 0;

		if (relay_has_data(dev)) {
			rv = relay_upload(dev, &ctx);
		}
		xiao_unpin(dev);

		if (rv < 0) {
			failed = true;
			break;
		}
		more |= (rv > 0);
	}

done:
	memfault_zephyr_port_http_close_socket(&ctx);

	if (failed) {
		LOG_WRN("Upload failed, retrying in %u s", retry_secs);
		uplink_schedule(&retry_work, K_SECONDS(retry_secs));
		retry_secs = MIN(retry_secs * 2, RETRY_MAX_SECS);
		return;
	}

	retry_secs = RETRY_MIN_SECS;
	/* anything_to_upload() also resumes XIAOs that were paused only because
	 * the shared buffer pool was low, which has drained by now
	 */
	if (more || anything_to_upload()) {
		uplink_kick();
	}
}

static void retry_fn(struct k_work *work)
{
	uplink_kick();
}

/* ---- Coming online and periodic tick ---- */

static void online_fn(struct k_work *work)
{
	LOG_INF("Online");

	if (!came_online_before) {
		came_online_before = true;
		/* Send a heartbeat right away instead of waiting an hour */
		memfault_metrics_heartbeat_debug_trigger();
		uplink_schedule(&tick_work, FIRST_TICK_DELAY);
	}

	time_sync_now();
	uplink_kick();
}

static void check_gateway_release(void)
{
	if (uplink_gateway_fota_active() || xiao_ota_busy()) {
		return; /* fota_download is in use */
	}

	int rv = memfault_zephyr_fota_start();

	if (rv == 1) {
		atomic_set(&gateway_fota_active, 1);
	} else if (rv < 0) {
		LOG_WRN("Gateway release check failed (%d)", rv);
	}
}

static void tick_fn(struct k_work *work)
{
	uplink_schedule(&tick_work, K_SECONDS(CONFIG_GATEWAY_TICK_INTERVAL_SECS));

	if (!uplink_online()) {
		return;
	}

	time_sync_now();
	uplink_kick();
	check_gateway_release();
	xiao_ota_tick();
}

/* ---- Gateway FOTA ---- */

static void gateway_fota_reboot_fn(struct k_work *work)
{
	/* Last chance to upload queued XIAO chunks: they are only in RAM */
	drain_fn(NULL);
	LOG_INF("Gateway update downloaded, rebooting to install");
	memfault_platform_reboot();
}

/*
 * Replaces the Memfault SDK's handler (CONFIG_MEMFAULT_FOTA_DOWNLOAD_CALLBACK_CUSTOM),
 * which reboots straight from the download thread. Only the gateway's own
 * update uses it; XIAO updates have their own callback.
 */
void memfault_fota_download_callback(const struct fota_download_evt *evt)
{
	switch (evt->id) {
	case FOTA_DOWNLOAD_EVT_FINISHED:
		uplink_submit(&gateway_fota_reboot_work);
		break;
	case FOTA_DOWNLOAD_EVT_ERROR:
	case FOTA_DOWNLOAD_EVT_CANCELLED:
		LOG_ERR("Gateway update download failed");
		atomic_set(&gateway_fota_active, 0);
		break;
	default:
		break;
	}
}
