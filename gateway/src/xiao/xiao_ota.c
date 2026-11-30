/*
 * See xiao_ota.h for the state machine. Everything below runs on the uplink
 * thread (ota_step), except download_cb (fota_download's thread) and the
 * Bluetooth event functions, which only set flags and submit ota_step.
 */

#include "xiao_ota.h"

#include <errno.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <zephyr/mgmt/mcumgr/smp/smp_client.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt_defines.h>
#include <zcbor_decode.h>
#include <dfu/dfu_target_smp.h>
#include <net/fota_download.h>
/* fota_download_util_client_init(): the only way to point fota_download at
 * the SMP target (same as NCS's nrf_cloud_download.c)
 */
#include <fota_download_util.h>
#include <memfault/metrics/metrics.h>
#include <memfault/ports/zephyr/http.h>
#include <memfault/ports/zephyr/root_cert_storage.h>

#include "xiao.h"
#include "../ble/link.h"
#include "../ble/smp_bt_client.h"
#include "../uplink/uplink.h"

LOG_MODULE_REGISTER(xiao_ota, LOG_LEVEL_INF);

/* The Memfault SDK's MCUmgr group (CONFIG_MEMFAULT_MCUMGR_GRP on the XIAO) */
#define MGMT_GROUP_ID_MEMFAULT 128
#define MEMFAULT_MGMT_ID_DEVICE_INFO 0
#define SMP_TIMEOUT_SECS 5

enum {
	EVT_READY = BIT(0),     /* connected with SMP */
	EVT_LOST = BIT(1),      /* disconnected */
	EVT_CHECK_NOW = BIT(2), /* shell: "xiao ota check" */
	EVT_START_NOW = BIT(3), /* shell: "xiao ota start" */
};

enum {
	DL_FINISHED = BIT(0),
	DL_FAILED = BIT(1),
};

enum outcome { OTA_DONE, OTA_RETRY, OTA_REVERTED };

static const int memfault_certs[] = {MEMFAULT_ROOT_CERTS_ID_LIST};

/* The XIAO being updated (ACTIVE or REBOOTING); pinned while set */
static struct xiao *active;
/* Memfault's download URL (release with memfault_zephyr_port_release_download_url);
 * fota_download keeps pointers into it while downloading
 */
static char *download_url;
static atomic_t download_events;

/* Client for the Memfault group; dfu_target_smp has its own for images */
static struct smp_client_object memfault_grp;

static atomic_t auto_updates = ATOMIC_INIT(IS_ENABLED(CONFIG_GATEWAY_XIAO_OTA_AUTO));

static void ota_step(struct k_work *work);
static K_WORK_DEFINE(ota_step_work, ota_step);
static K_WORK_DELAYABLE_DEFINE(ota_timer_work, ota_step);

/* ---- Events from other threads ---- */

void xiao_ota_device_ready(struct xiao *dev)
{
	atomic_or(&dev->ota.events, EVT_READY);
	uplink_submit(&ota_step_work);
}

void xiao_ota_device_lost(struct xiao *dev)
{
	atomic_or(&dev->ota.events, EVT_LOST);
	uplink_submit(&ota_step_work);
}

void xiao_ota_request_check(struct xiao *dev)
{
	atomic_or(&dev->ota.events, EVT_CHECK_NOW);
	uplink_submit(&ota_step_work);
}

void xiao_ota_request_start(struct xiao *dev)
{
	atomic_or(&dev->ota.events, EVT_START_NOW);
	uplink_submit(&ota_step_work);
}

void xiao_ota_set_auto(bool on)
{
	atomic_set(&auto_updates, on);
	uplink_submit(&ota_step_work); /* start anything already queued */
}

bool xiao_ota_get_auto(void)
{
	return atomic_get(&auto_updates);
}

const char *xiao_ota_state_str(enum xiao_ota_state state)
{
	switch (state) {
	case XIAO_OTA_IDLE:
		return "idle";
	case XIAO_OTA_QUEUED:
		return "update available";
	case XIAO_OTA_ACTIVE:
		return "updating";
	case XIAO_OTA_REBOOTING:
		return "rebooting into update";
	}
	return "?";
}

static void download_cb(const struct fota_download_evt *evt)
{
	switch (evt->id) {
	case FOTA_DOWNLOAD_EVT_PROGRESS:
		LOG_DBG("XIAO update %d%%", evt->progress);
		return;
	case FOTA_DOWNLOAD_EVT_FINISHED:
		atomic_or(&download_events, DL_FINISHED);
		break;
	case FOTA_DOWNLOAD_EVT_ERROR:
	case FOTA_DOWNLOAD_EVT_CANCELLED:
		atomic_or(&download_events, DL_FAILED);
		break;
	default:
		return;
	}
	uplink_submit(&ota_step_work);
}

/* ---- Queries ---- */

void xiao_ota_tick(void)
{
	ota_step(NULL);
}

bool xiao_ota_busy(void)
{
	return active != NULL;
}

bool xiao_ota_can_forget(const struct xiao *dev)
{
	return dev->ota.state == XIAO_OTA_IDLE || dev->ota.state == XIAO_OTA_QUEUED;
}

/* ---- SMP helpers ---- */

static bool connected(struct xiao *dev)
{
	return dev->link != NULL;
}

/* Point the SMP transport at dev's connection. */
static int smp_bind(struct xiao *dev)
{
	int err = -ENOTCONN;

	xiao_lock();
	if (dev->link != NULL) {
		err = smp_bt_client_bind(dev->link);
	}
	xiao_unlock();
	return err;
}

struct device_info_req {
	struct k_sem done;
	int err;
	struct mflt_identity *info;
};

static void copy_str(char *dst, size_t size, const struct zcbor_string *src)
{
	size_t n = MIN(src->len, size - 1);

	memcpy(dst, src->value, n);
	dst[n] = '\0';
}

/* SMP work queue: decode {"device_serial", "hardware_version",
 * "software_type", "current_version"} from the Memfault group.
 */
static int device_info_rsp(struct net_buf *nb, void *user_data)
{
	struct device_info_req *req = user_data;
	struct mflt_identity *info = req->info;
	int found = 0;

	if (nb == NULL) {
		req->err = -ETIMEDOUT;
		goto out;
	}

	ZCBOR_STATE_D(zsd, 2, nb->data, nb->len, 1, 0);

	if (!zcbor_map_start_decode(zsd)) {
		req->err = -EBADMSG;
		goto out;
	}
	while (!zcbor_array_at_end(zsd)) {
		struct zcbor_string key, value;

		if (!zcbor_tstr_decode(zsd, &key)) {
			break;
		}
		if (!zcbor_tstr_decode(zsd, &value)) {
			zcbor_any_skip(zsd, NULL); /* e.g. "rc": error code */
			continue;
		}
#define KEY_IS(lit) (key.len == sizeof(lit) - 1 && memcmp(key.value, lit, key.len) == 0)
		if (KEY_IS("device_serial")) {
			copy_str(info->serial, sizeof(info->serial), &value);
			found++;
		} else if (KEY_IS("hardware_version")) {
			copy_str(info->hw_version, sizeof(info->hw_version), &value);
			found++;
		} else if (KEY_IS("software_type")) {
			copy_str(info->sw_type, sizeof(info->sw_type), &value);
			found++;
		} else if (KEY_IS("current_version")) {
			copy_str(info->sw_version, sizeof(info->sw_version), &value);
			found++;
		}
#undef KEY_IS
	}
	req->err = (found == 4) ? 0 : -ENODATA;

out:
	k_sem_give(&req->done);
	return 0;
}

/* Read the XIAO's Memfault device info over SMP. smp_bind() first. */
static int read_device_info(struct mflt_identity *info)
{
	struct device_info_req req = {.info = info};
	struct net_buf *nb;
	int rc;

	k_sem_init(&req.done, 0, 1);

	nb = smp_client_buf_allocation(&memfault_grp, MGMT_GROUP_ID_MEMFAULT,
				       MEMFAULT_MGMT_ID_DEVICE_INFO, MGMT_OP_READ,
				       SMP_MCUMGR_VERSION_1);
	if (nb == NULL) {
		return -ENOMEM;
	}
	net_buf_add_u8(nb, 0xa0); /* empty CBOR map: no parameters */

	rc = smp_client_send_cmd(&memfault_grp, nb, device_info_rsp, &req, SMP_TIMEOUT_SECS);
	if (rc) {
		smp_client_buf_free(nb);
		return -EIO;
	}

	k_sem_take(&req.done, K_FOREVER); /* the SMP client times out by itself */
	return req.err;
}

static int get_download_url(void *arg)
{
	return memfault_zephyr_port_get_download_url((char **)arg);
}

/* ---- Steps ---- */

static void finish(struct xiao *dev, enum outcome outcome)
{
	int64_t now = k_uptime_get();

	switch (outcome) {
	case OTA_DONE:
		LOG_INF("%s: updated to %s", dev->id.serial, dev->id.sw_version);
		MEMFAULT_METRIC_ADD(xiao_ota_success, 1);
		dev->ota.next_check_ms = now + CONFIG_GATEWAY_XIAO_OTA_CHECK_INTERVAL_SECS * 1000LL;
		break;
	case OTA_REVERTED:
		LOG_ERR("%s: update reverted, still on %s", dev->id.serial,
			dev->ota.version_before);
		MEMFAULT_METRIC_ADD(xiao_ota_failure, 1);
		strcpy(dev->ota.held_version, dev->ota.version_before);
		dev->ota.hold_until_ms = now + CONFIG_GATEWAY_XIAO_OTA_REVERT_BACKOFF_SECS * 1000LL;
		dev->ota.next_check_ms = now + CONFIG_GATEWAY_XIAO_OTA_CHECK_INTERVAL_SECS * 1000LL;
		break;
	case OTA_RETRY:
		LOG_WRN("%s: update interrupted, retrying later", dev->id.serial);
		MEMFAULT_METRIC_ADD(xiao_ota_failure, 1);
		dev->ota.next_check_ms = now + CONFIG_GATEWAY_XIAO_OTA_RETRY_SECS * 1000LL;
		uplink_schedule(&ota_timer_work, K_SECONDS(CONFIG_GATEWAY_XIAO_OTA_RETRY_SECS));
		break;
	}

	dev->ota.state = XIAO_OTA_IDLE;
	dev->ota.approved = false;
	smp_bt_client_unbind();
	memfault_zephyr_port_release_download_url(&download_url);
	atomic_clear(&download_events);

	if (dev == active) {
		active = NULL;
		xiao_unpin(dev);
	}
	xiao_stream_changed(dev); /* resume MDS */
	uplink_submit(&ota_step_work); /* next in queue */
}

/*
 * A check: read the XIAO's versions, then
 *  - after an update (REBOOTING): confirm the new image, or note the revert,
 *  - otherwise: ask Memfault for a release and queue the XIAO if there is one.
 */
static void check(struct xiao *dev)
{
	struct mflt_identity info = {0};
	int64_t now = k_uptime_get();
	char *url = NULL;
	int rv;

	dev->ota.next_check_ms = now + CONFIG_GATEWAY_XIAO_OTA_CHECK_INTERVAL_SECS * 1000LL;

	rv = smp_bind(dev);
	if (rv == 0) {
		rv = read_device_info(&info);
	}
	if (rv) {
		LOG_WRN("%s: device info over SMP failed (%d)", dev->id.serial, rv);
		smp_bt_client_unbind();
		dev->ota.next_check_ms = now + CONFIG_GATEWAY_XIAO_OTA_RETRY_SECS * 1000LL;
		uplink_schedule(&ota_timer_work, K_SECONDS(CONFIG_GATEWAY_XIAO_OTA_RETRY_SECS));
		return;
	}
	if (strcmp(info.serial, dev->id.serial) != 0) {
		LOG_WRN("%s: SMP reports serial %s", dev->id.serial, info.serial);
	}

	/* Only the uplink thread reads these (through the mflt_as() hook) */
	strcpy(dev->id.hw_version, info.hw_version);
	strcpy(dev->id.sw_type, info.sw_type);
	strcpy(dev->id.sw_version, info.sw_version);
	dev->id.ota_info_valid = true;

	if (dev->ota.state == XIAO_OTA_REBOOTING) {
		if (strcmp(info.sw_version, dev->ota.version_before) == 0) {
			finish(dev, OTA_REVERTED);
		} else if (dfu_target_smp_confirm_image() == 0) {
			finish(dev, OTA_DONE);
		} else {
			LOG_ERR("%s: confirm failed; MCUboot will revert on next reset",
				dev->id.serial);
			finish(dev, OTA_REVERTED);
		}
		return;
	}
	smp_bt_client_unbind();

	if (strcmp(info.sw_version, dev->ota.held_version) == 0 && now < dev->ota.hold_until_ms) {
		return; /* this update reverted recently */
	}

	rv = mflt_as(&dev->id, get_download_url, &url);
	if (rv > 0) {
		LOG_INF("%s: update available for %s", dev->id.serial, info.sw_version);
		if (!xiao_ota_get_auto() && !dev->ota.approved) {
			LOG_INF("Automatic updates are off: \"xiao ota start %s\" to install",
				dev->id.serial);
		}
		dev->ota.state = XIAO_OTA_QUEUED;
		dev->ota.queued_at_ms = now;
		/* Fetched again when its turn comes: URLs expire */
		memfault_zephyr_port_release_download_url(&url);
	} else if (rv == 0) {
		LOG_INF("%s: up to date (%s)", dev->id.serial, info.sw_version);
		dev->ota.approved = false; /* don't auto-start some later release */
	} else {
		LOG_WRN("%s: release check failed (%d)", dev->id.serial, rv);
	}
}

/* Stream the release from Memfault straight into the XIAO's slot 1. */
static void start_update(struct xiao *dev)
{
	int rv;

	rv = mflt_as(&dev->id, get_download_url, &download_url);
	if (rv <= 0) {
		/* Withdrawn meanwhile, or a network error: check again later */
		dev->ota.state = XIAO_OTA_IDLE;
		return;
	}

	if (smp_bind(dev) != 0) {
		memfault_zephyr_port_release_download_url(&download_url);
		return; /* stays QUEUED until it reconnects */
	}

	strcpy(dev->ota.version_before, dev->id.sw_version);
	active = dev;
	atomic_inc(&dev->pins);
	dev->ota.state = XIAO_OTA_ACTIVE;
	xiao_stream_changed(dev); /* pause MDS: the link is for the image now */

	/* "https://host/path?query": fota_download wants "https://host" and
	 * "path?query" (same split as the Memfault SDK's own FOTA)
	 */
	char *host_start = strstr(download_url, "://");
	char *file;

	host_start = host_start ? host_start + 3 : download_url;
	file = strchr(host_start, '/');
	if (file == NULL) {
		finish(dev, OTA_RETRY);
		return;
	}
	*file++ = '\0';

	LOG_INF("%s: updating from %s", dev->id.serial, dev->ota.version_before);

	atomic_clear(&download_events);
	rv = fota_download_util_client_init(download_cb, true);
	if (rv == 0) {
		rv = fota_download(download_url, file, memfault_certs, ARRAY_SIZE(memfault_certs),
				   0, CONFIG_MEMFAULT_FOTA_HTTP_FRAG_SIZE,
				   DFU_TARGET_IMAGE_TYPE_SMP);
	}
	if (rv) {
		LOG_ERR("%s: download start failed (%d)", dev->id.serial, rv);
		finish(dev, OTA_RETRY);
	}
}

/* The image is in the XIAO's slot 1 and marked for test: reset the XIAO. */
static void reboot_into_update(struct xiao *dev)
{
	int rv = dfu_target_smp_reboot();

	smp_bt_client_unbind();
	memfault_zephyr_port_release_download_url(&download_url);

	if (rv) {
		LOG_ERR("%s: reset over SMP failed (%d)", dev->id.serial, rv);
		finish(dev, OTA_RETRY);
		return;
	}

	LOG_INF("%s: image sent, XIAO rebooting", dev->id.serial);
	dev->ota.state = XIAO_OTA_REBOOTING;
	dev->ota.reboot_seen = false; /* until the link drops (check_due()) */
	dev->ota.next_check_ms = 0; /* verify as soon as it reconnects */
	dev->ota.reboot_deadline_ms =
		k_uptime_get() + CONFIG_GATEWAY_XIAO_OTA_REBOOT_TIMEOUT_SECS * 1000LL;
	uplink_schedule(&ota_timer_work, K_SECONDS(CONFIG_GATEWAY_XIAO_OTA_REBOOT_TIMEOUT_SECS));
}

static void handle_download_events(void)
{
	atomic_val_t events = atomic_clear(&download_events);

	if (active == NULL || active->ota.state != XIAO_OTA_ACTIVE) {
		return;
	}
	if (events & DL_FAILED) {
		finish(active, OTA_RETRY);
	} else if (events & DL_FINISHED) {
		reboot_into_update(active);
	}
}

/* Bluetooth events and timeouts for one XIAO. */
static void handle_device_events(struct xiao *dev, int64_t now)
{
	atomic_val_t events = atomic_clear(&dev->ota.events);

	if (events & (EVT_CHECK_NOW | EVT_START_NOW)) {
		dev->ota.next_check_ms = 0; /* an idle XIAO is checked this step */
	}
	if (events & EVT_START_NOW) {
		dev->ota.approved = true;
	}

	if ((events & EVT_LOST) && dev == active && dev->ota.state == XIAO_OTA_ACTIVE) {
		/* The download callback then reports CANCELLED; finish() first
		 * so that is ignored.
		 */
		fota_download_cancel();
		finish(dev, OTA_RETRY);
	}

	if ((events & EVT_LOST) && dev->ota.state == XIAO_OTA_REBOOTING) {
		dev->ota.reboot_seen = true;
	}

	if (dev->ota.state == XIAO_OTA_REBOOTING && !connected(dev) &&
	    now >= dev->ota.reboot_deadline_ms) {
		LOG_ERR("%s: didn't come back after the update", dev->id.serial);
		finish(dev, OTA_RETRY);
	}
}

static bool check_due(struct xiao *dev, int64_t now)
{
	if (!connected(dev)) {
		return false;
	}
	/* REBOOTING: back after the update, verify it. Not before the link has
	 * dropped: the XIAO answers SMP for a moment after the reset command,
	 * still on the old image, which looked like a revert
	 */
	if (dev->ota.state == XIAO_OTA_REBOOTING && !dev->ota.reboot_seen) {
		return false;
	}
	return (dev->ota.state == XIAO_OTA_IDLE || dev->ota.state == XIAO_OTA_REBOOTING) &&
	       now >= dev->ota.next_check_ms;
}

static void ota_step(struct k_work *work)
{
	int64_t now = k_uptime_get();
	struct xiao *dev, *next = NULL;
	int pos = -1;

	handle_download_events();

	pos = -1;
	while ((dev = xiao_pin_next(&pos)) != NULL) {
		handle_device_events(dev, now);
		xiao_unpin(dev);
	}

	/* While an image is streaming, the SMP link belongs to the download */
	if (active != NULL && active->ota.state == XIAO_OTA_ACTIVE) {
		return;
	}
	if (!uplink_online()) {
		return;
	}

	/* One check per step, so uploads can run in between */
	pos = -1;
	while ((dev = xiao_pin_next(&pos)) != NULL) {
		bool due = check_due(dev, now);

		if (due) {
			check(dev);
		}
		xiao_unpin(dev);
		if (due) {
			uplink_submit(&ota_step_work);
			return;
		}
	}

	/* Start the longest-waiting queued update */
	if (active != NULL || uplink_gateway_fota_active()) {
		return;
	}
	pos = -1;
	while ((dev = xiao_pin_next(&pos)) != NULL) {
		if (dev->ota.state == XIAO_OTA_QUEUED && connected(dev) &&
		    (xiao_ota_get_auto() || dev->ota.approved) &&
		    (next == NULL || dev->ota.queued_at_ms < next->ota.queued_at_ms)) {
			if (next != NULL) {
				xiao_unpin(next);
			}
			next = dev; /* stays pinned */
			continue;
		}
		xiao_unpin(dev);
	}
	if (next != NULL) {
		start_update(next);
		xiao_unpin(next);
	}
}

int xiao_ota_init(void)
{
	int err;

	err = smp_bt_client_init();
	if (err) {
		return err;
	}
	err = dfu_target_smp_client_init();
	if (err) {
		return err;
	}
	return smp_client_object_init(&memfault_grp, SMP_SERIAL_TRANSPORT);
}
