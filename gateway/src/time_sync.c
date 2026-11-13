/* See time_sync.h. */

#include "time_sync.h"

#include <errno.h>
#include <stdbool.h>
#include <time.h>
#include <zephyr/sys/util.h>
/* cts.h needs bool and BIT() included first */
#include <zephyr/bluetooth/services/cts.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/sntp.h>
#include <zephyr/sys/clock.h>

LOG_MODULE_REGISTER(time_sync, LOG_LEVEL_INF);

#define SNTP_TIMEOUT_MS 3000
/* Anything before this means the clock was never set */
#define VALID_AFTER_UNIX 1672531200 /* 2023-01-01 */

static bool clock_valid(int64_t *unix_ms)
{
	struct timespec ts;

	if (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) != 0 || ts.tv_sec < VALID_AFTER_UNIX) {
		return false;
	}
	*unix_ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	return true;
}

void time_sync_now(void)
{
	struct sntp_time sntp;
	struct timespec ts;
	int err;

	err = sntp_simple(CONFIG_GATEWAY_SNTP_SERVER, SNTP_TIMEOUT_MS, &sntp);
	if (err) {
		LOG_WRN("SNTP failed (%d)", err);
		return;
	}

	ts.tv_sec = (time_t)sntp.seconds;
	ts.tv_nsec = (long)(((uint64_t)sntp.fraction * 1000000000ULL) >> 32);
	err = sys_clock_settime(SYS_CLOCK_REALTIME, &ts);
	if (err) {
		LOG_ERR("Setting clock failed (%d)", err);
		return;
	}
	LOG_INF("Clock set: %lld", (long long)ts.tv_sec);

	/* Tell subscribed XIAOs (fails harmlessly if none are) */
	(void)bt_cts_send_notification(BT_CTS_UPDATE_REASON_EXTERNAL_REF);
}

/* ---- Current Time Service ---- */
// CS: these are callbacks that get registered with the BLE current time service in Zephyr calls

static int fill_current_time(struct bt_cts_time_format *cts_time)
{
	int64_t unix_ms;

	if (!clock_valid(&unix_ms)) {
		return -ENODATA; /* clients get an ATT error until the first sync */
	}
	return bt_cts_time_from_unix_ms(cts_time, unix_ms);
}

static int fill_local_time(struct bt_cts_local_time *local_time)
{
	/* Times are UTC */
	local_time->timezone_offset = 0;
	local_time->dst_offset = BT_CTS_DST_OFFSET_STANDARD_TIME;
	return 0;
}

static const struct bt_cts_cb cts_callbacks = {
	/* No cts_time_write: clients can't set the gateway's clock */
	.fill_current_cts_time = fill_current_time,
	.fill_current_cts_local_time = fill_local_time,
};

int time_sync_init(void)
{
	return bt_cts_init(&cts_callbacks);
}
