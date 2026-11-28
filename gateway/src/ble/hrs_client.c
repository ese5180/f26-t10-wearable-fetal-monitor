/* See hrs_client.h. */

#include "hrs_client.h"

#include <errno.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <bluetooth/gatt_dm.h>
#include <zephyr/sys/byteorder.h>

#include "link.h"
#include "../uplink/vitals.h"
#include "../xiao/xiao.h"

LOG_MODULE_REGISTER(hrs_client, LOG_LEVEL_INF);

static uint8_t hr_notify(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
			 const void *data, uint16_t length)
{
	struct link *link = CONTAINER_OF(params, struct link, hrs.sub);
	const uint8_t *hrm = data;

	if (data == NULL) {
		params->value_handle = 0;
		return BT_GATT_ITER_STOP;
	}

	/* The XIAO's Heart Rate Service carries the fetal heart rate.
	 * Flags bit 0: value is uint16 (else uint8).
	 */
	uint16_t bpm = 0;

	if (length >= 2 && !(hrm[0] & 0x01)) {
		bpm = hrm[1];
	} else if (length >= 3 && (hrm[0] & 0x01)) {
		bpm = sys_get_le16(&hrm[1]);
	}
	if (bpm != 0) {
		LOG_DBG("%s: %u bpm", link->dev ? link->dev->id.serial : "?", bpm);
		vitals_record_fhr(link->dev, bpm);
	}
	return BT_GATT_ITER_CONTINUE;
}

int hrs_client_assign(struct link *link, struct bt_gatt_dm *dm)
{
	const struct bt_gatt_dm_attr *chrc = bt_gatt_dm_char_by_uuid(dm, BT_UUID_HRS_MEASUREMENT);
	const struct bt_gatt_dm_attr *value, *ccc;

	memset(&link->hrs, 0, sizeof(link->hrs));
	if (chrc == NULL) {
		return -ENOENT;
	}
	value = bt_gatt_dm_desc_by_uuid(dm, chrc, BT_UUID_HRS_MEASUREMENT);
	ccc = bt_gatt_dm_desc_by_uuid(dm, chrc, BT_UUID_GATT_CCC);
	if (value == NULL || ccc == NULL) {
		return -ENOENT;
	}

	link->hrs.sub.value_handle = value->handle;
	link->hrs.sub.ccc_handle = ccc->handle;
	return 0;
}

static void hr_subscribed(struct bt_conn *conn, uint8_t err,
			  struct bt_gatt_subscribe_params *params)
{
	struct link *link = CONTAINER_OF(params, struct link, hrs.sub);

	link->hrs.subscribe_done(link, err ? -EIO : 0);
}

int hrs_client_subscribe(struct link *link, void (*done)(struct link *link, int err))
{
	if (link->hrs.sub.value_handle == 0) {
		return -ENOENT;
	}
	link->hrs.subscribe_done = done;
	link->hrs.sub.notify = hr_notify;
	link->hrs.sub.subscribe = hr_subscribed;
	link->hrs.sub.value = BT_GATT_CCC_NOTIFY;

	int err = bt_gatt_subscribe(link->conn, &link->hrs.sub);

	if (err == -EALREADY) {
		done(link, 0);
		return 0;
	}
	return err;
}
