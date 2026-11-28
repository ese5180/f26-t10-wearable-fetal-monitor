/* See fhr_client.h. */

#include "fhr_client.h"

#include <errno.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <bluetooth/gatt_dm.h>

#include "fhr_wire.h"
#include "link.h"
#include "../uplink/vitals.h"
#include "../xiao/xiao.h"

LOG_MODULE_REGISTER(fhr_client, LOG_LEVEL_INF);

static const struct bt_uuid_128 data_uuid = BT_UUID_INIT_128(BT_UUID_SONIC_FHR_DATA_VAL);
static const struct bt_uuid_128 ctrl_uuid = BT_UUID_INIT_128(BT_UUID_SONIC_FHR_CTRL_VAL);

static uint8_t on_batch(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
			const void *data, uint16_t length)
{
	struct link *link = CONTAINER_OF(params, struct link, fhr.sub);
	struct fhr_batch b;

	if (data == NULL) {
		params->value_handle = 0;
		return BT_GATT_ITER_STOP;
	}
	if (!fhr_wire_decode(data, length, &b)) {
		LOG_WRN("%s: malformed heart rate batch (%u bytes)",
			link->dev ? link->dev->id.serial : "?", length);
		return BT_GATT_ITER_CONTINUE;
	}
	LOG_DBG("%s: readings %u-%u, %u bpm", link->dev ? link->dev->id.serial : "?", b.seq,
		b.seq + b.n - 1, b.v[b.n - 1]);
	vitals_record_batch(link->dev, &b);
	return BT_GATT_ITER_CONTINUE;
}

int fhr_client_assign(struct link *link, struct bt_gatt_dm *dm)
{
	const struct bt_gatt_dm_attr *data_chrc, *data, *ccc, *ctrl_chrc, *ctrl;

	memset(&link->fhr, 0, sizeof(link->fhr));
	data_chrc = bt_gatt_dm_char_by_uuid(dm, &data_uuid.uuid);
	ctrl_chrc = bt_gatt_dm_char_by_uuid(dm, &ctrl_uuid.uuid);
	if (data_chrc == NULL || ctrl_chrc == NULL) {
		return -ENOENT;
	}
	data = bt_gatt_dm_desc_by_uuid(dm, data_chrc, &data_uuid.uuid);
	ccc = bt_gatt_dm_desc_by_uuid(dm, data_chrc, BT_UUID_GATT_CCC);
	ctrl = bt_gatt_dm_desc_by_uuid(dm, ctrl_chrc, &ctrl_uuid.uuid);
	if (data == NULL || ccc == NULL || ctrl == NULL) {
		return -ENOENT;
	}
	link->fhr.sub.value_handle = data->handle;
	link->fhr.sub.ccc_handle = ccc->handle;
	link->fhr.ctrl_handle = ctrl->handle;
	return 0;
}

static void subscribed(struct bt_conn *conn, uint8_t err, struct bt_gatt_subscribe_params *params)
{
	struct link *link = CONTAINER_OF(params, struct link, fhr.sub);

	link->fhr.subscribe_done(link, err ? -EIO : 0);
}

int fhr_client_subscribe(struct link *link, void (*done)(struct link *link, int err))
{
	if (link->fhr.sub.value_handle == 0) {
		return -ENOENT;
	}
	/* The XIAO resends everything unacknowledged once subscribed; batches
	 * still queued from an earlier connection would only be duplicates
	 */
	vitals_clear(link->dev);

	link->fhr.subscribe_done = done;
	link->fhr.sub.notify = on_batch;
	link->fhr.sub.subscribe = subscribed;
	link->fhr.sub.value = BT_GATT_CCC_NOTIFY;

	int err = bt_gatt_subscribe(link->conn, &link->fhr.sub);

	if (err == -EALREADY) {
		done(link, 0);
		return 0;
	}
	return err;
}

void fhr_client_ack(struct xiao *dev, const struct fhr_range *ranges, size_t n)
{
	struct bt_conn *conn = NULL;
	uint16_t handle = 0;
	uint8_t msg[FHR_ACK_RANGES_LEN(FHR_ACK_RANGES_MAX)];

	xiao_lock();
	if (dev->link != NULL && dev->link->fhr.ctrl_handle != 0) {
		conn = bt_conn_ref(dev->link->conn);
		handle = dev->link->fhr.ctrl_handle;
	}
	xiao_unlock();
	if (conn == NULL) {
		return;
	}
	size_t len = fhr_wire_ack_ranges(ranges, MIN(n, FHR_ACK_RANGES_MAX), msg);
	int err = bt_gatt_write_without_response(conn, handle, msg, len, false);

	if (err) {
		LOG_WRN("%s: acknowledgement not sent (%d); the XIAO will resend", dev->id.serial,
			err);
	}
	bt_conn_unref(conn);
}
