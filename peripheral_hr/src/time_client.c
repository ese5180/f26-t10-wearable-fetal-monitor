/* See time_client.h. */

#include "time_client.h"

#include <time.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/timeutil.h>
#include <bluetooth/gatt_dm.h>
#include <bluetooth/services/cts_client.h>

static struct bt_cts_client cts;
static const struct bt_uuid_16 cts_uuid = BT_UUID_INIT_16(BT_UUID_CTS_VAL);

static void set_clock(const struct bt_cts_current_time *current_time)
{
	const struct bt_cts_exact_time_256 *t = &current_time->exact_time_256;
	struct tm tm = {
		.tm_year = t->year - 1900,
		.tm_mon = t->month - 1,
		.tm_mday = t->day,
		.tm_hour = t->hours,
		.tm_min = t->minutes,
		.tm_sec = t->seconds,
	};
	struct timespec ts = {
		.tv_sec = (time_t)timeutil_timegm64(&tm),
		.tv_nsec = (long)t->fractions256 * (1000000000L / 256),
	};
	int err = sys_clock_settime(SYS_CLOCK_REALTIME, &ts);

	if (err) {
		printk("Setting clock failed (err %d)\n", err);
	} else {
		printk("Clock set from gateway: %04u-%02u-%02u %02u:%02u:%02u UTC\n", t->year,
		       t->month, t->day, t->hours, t->minutes, t->seconds);
	}
}

static void time_read(struct bt_cts_client *client, struct bt_cts_current_time *current_time,
		      int err)
{
	if (err) {
		/* The gateway hasn't synced its clock yet; it notifies when it does */
		printk("Gateway time not available yet (err %d)\n", err);
		return;
	}
	set_clock(current_time);
}

static void time_notified(struct bt_cts_client *client, struct bt_cts_current_time *current_time)
{
	set_clock(current_time);
}

static void discovery_completed(struct bt_gatt_dm *dm, void *context)
{
	int err = bt_cts_handles_assign(dm, &cts);

	bt_gatt_dm_data_release(dm);
	if (err) {
		printk("Current Time Service incomplete (err %d)\n", err);
		return;
	}

	err = bt_cts_subscribe_current_time(&cts, time_notified);
	if (err) {
		printk("Current time subscribe failed (err %d)\n", err);
	}
	err = bt_cts_read_current_time(&cts, time_read);
	if (err) {
		printk("Current time read failed (err %d)\n", err);
	}
}

static void service_not_found(struct bt_conn *conn, void *context)
{
	/* Not the gateway (e.g. nRF Connect Device Manager) */
}

static void discovery_error(struct bt_conn *conn, int err, void *context)
{
	printk("Current Time Service discovery failed (err %d)\n", err);
}

static const struct bt_gatt_dm_cb discovery_cb = {
	.completed = discovery_completed,
	.service_not_found = service_not_found,
	.error_found = discovery_error,
};

void time_client_start(struct bt_conn *conn)
{
	int err = bt_cts_client_init(&cts);

	if (err) {
		printk("CTS client init failed (err %d)\n", err);
		return;
	}

	err = bt_gatt_dm_start(conn, &cts_uuid.uuid, &discovery_cb, NULL);
	if (err) {
		printk("Current Time Service discovery failed to start (err %d)\n", err);
	}
}
