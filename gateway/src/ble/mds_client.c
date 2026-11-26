/* See mds_client.h. */

#include "mds_client.h"

#include <errno.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <bluetooth/gatt_dm.h>
#include <bluetooth/services/mds.h>

#include "link.h"
#include "../uplink/relay.h"
#include "../xiao/xiao.h"

LOG_MODULE_REGISTER(mds_client, LOG_LEVEL_INF);

#define AUTH_PREFIX "Memfault-Project-Key:"

enum { MDS_EXPORT_OFF = 0x00, MDS_EXPORT_ON = 0x01 };

/* A stream write that couldn't be sent or was rejected is retried after this.
 * Usually it failed because all ATT request slots (CONFIG_BT_ATT_TX_COUNT,
 * shared by every connection) were busy: writes from the system workqueue
 * don't wait for one.
 */
#define STREAM_RETRY K_MSEC(500)

static uint16_t value_handle(struct bt_gatt_dm *dm, const struct bt_uuid *uuid,
			     uint16_t *ccc_handle)
{
	const struct bt_gatt_dm_attr *chrc = bt_gatt_dm_char_by_uuid(dm, uuid);
	const struct bt_gatt_dm_attr *attr;

	if (chrc == NULL) {
		return 0;
	}
	if (ccc_handle != NULL) {
		attr = bt_gatt_dm_desc_by_uuid(dm, chrc, BT_UUID_GATT_CCC);
		*ccc_handle = attr ? attr->handle : 0;
	}
	attr = bt_gatt_dm_desc_by_uuid(dm, chrc, uuid);
	return attr ? attr->handle : 0;
}

int mds_client_assign(struct link *link, struct bt_gatt_dm *dm)
{
	struct mds_client *mds = &link->mds;

	memset(mds, 0, sizeof(*mds));
	mds->stream_on = -1;
	mds->device_id_handle = value_handle(dm, BT_UUID_MDS_DEVICE_IDENTIFIER, NULL);
	mds->auth_handle = value_handle(dm, BT_UUID_MDS_AUTHORIZATION, NULL);
	mds->export_handle = value_handle(dm, BT_UUID_MDS_DATA_EXPORT, &mds->export_ccc_handle);

	if (!mds->device_id_handle || !mds->auth_handle || !mds->export_handle ||
	    !mds->export_ccc_handle) {
		LOG_ERR("MDS characteristics missing");
		return -ENOENT;
	}
	return 0;
}

/* ---- Identity: Device Identifier, then Authorization ---- */

static uint8_t identity_read_cb(struct bt_conn *conn, uint8_t err,
				struct bt_gatt_read_params *params, const void *data,
				uint16_t length);

static int read_string(struct link *link, uint16_t handle)
{
	struct mds_client *mds = &link->mds;

	mds->read_len = 0;
	mds->read.func = identity_read_cb;
	mds->read.handle_count = 1;
	mds->read.single.handle = handle;
	mds->read.single.offset = 0;
	return bt_gatt_read(link->conn, &mds->read);
}

static uint8_t identity_read_cb(struct bt_conn *conn, uint8_t err,
				struct bt_gatt_read_params *params, const void *data,
				uint16_t length)
{
	struct link *link = CONTAINER_OF(params, struct link, mds.read);
	struct mds_client *mds = &link->mds;
	bool reading_serial = (params->single.handle == mds->device_id_handle);
	char *buf = reading_serial ? mds->serial : mds->auth;
	size_t size = reading_serial ? sizeof(mds->serial) : sizeof(mds->auth);

	if (err) {
		LOG_ERR("MDS read failed (ATT err 0x%02x)", err);
		mds->identity_done(link, -EIO);
		return BT_GATT_ITER_STOP;
	}

	if (data != NULL) {
		/* Long values arrive in pieces */
		size_t n = MIN(length, size - 1 - mds->read_len);

		memcpy(&buf[mds->read_len], data, n);
		mds->read_len += n;
		return BT_GATT_ITER_CONTINUE;
	}

	buf[mds->read_len] = '\0';

	if (reading_serial) {
		int rv = read_string(link, mds->auth_handle);

		if (rv) {
			mds->identity_done(link, rv);
		}
	} else {
		mds->identity_done(link, mds->serial[0] ? 0 : -ENODATA);
	}
	return BT_GATT_ITER_STOP;
}

int mds_client_read_identity(struct link *link, void (*done)(struct link *link, int err))
{
	link->mds.identity_done = done;
	return read_string(link, link->mds.device_id_handle);
}

const char *mds_client_project_key(const struct link *link)
{
	const char *auth = link->mds.auth;

	if (strncmp(auth, AUTH_PREFIX, strlen(AUTH_PREFIX)) == 0) {
		return auth + strlen(AUTH_PREFIX);
	}
	return auth;
}

/* ---- Data Export: chunks into the relay ---- */

static uint8_t export_notify(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
			     const void *data, uint16_t length)
{
	struct link *link = CONTAINER_OF(params, struct link, mds.export_sub);

	if (data == NULL) {
		link->mds.subscribed = false;
		params->value_handle = 0;
		return BT_GATT_ITER_STOP;
	}

	if (link->dev != NULL) {
		relay_push(link->dev, data, length);
	}
	return BT_GATT_ITER_CONTINUE;
}

static void export_subscribed(struct link *link, int err)
{
	if (err == 0) {
		xiao_lock();
		link->mds.subscribed = true;
		xiao_unlock();

		/* Turns streaming on (unless the relay or an update wants it off) */
		xiao_stream_changed(link->dev);
	}
	link->mds.subscribe_done(link, err);
}

static void export_subscribe_cb(struct bt_conn *conn, uint8_t err,
				struct bt_gatt_subscribe_params *params)
{
	export_subscribed(CONTAINER_OF(params, struct link, mds.export_sub), err ? -EIO : 0);
}

int mds_client_subscribe(struct link *link, void (*done)(struct link *link, int err))
{
	struct mds_client *mds = &link->mds;
	int err;

	mds->subscribe_done = done;
	mds->export_sub.notify = export_notify;
	mds->export_sub.subscribe = export_subscribe_cb;
	mds->export_sub.value = BT_GATT_CCC_NOTIFY;
	mds->export_sub.value_handle = mds->export_handle;
	mds->export_sub.ccc_handle = mds->export_ccc_handle;

	err = bt_gatt_subscribe(link->conn, &mds->export_sub);
	if (err == -EALREADY) {
		export_subscribed(link, 0);
		return 0;
	}
	return err;
}

/* ---- Streaming on/off ---- */

static void export_write_cb(struct bt_conn *conn, uint8_t err, struct bt_gatt_write_params *params)
{
	struct link *link = CONTAINER_OF(params, struct link, mds.write);
	struct xiao *dev;

	xiao_lock();
	link->mds.write_in_flight = false;
	link->mds.stream_on = err ? -1 : link->mds.write_value;
	dev = link->dev;
	xiao_unlock();

	if (dev == NULL) {
		return; /* disconnected */
	}
	if (err) {
		LOG_WRN("MDS stream %s rejected (ATT err 0x%02x), retrying",
			link->mds.write_value ? "start" : "stop", err);
		k_work_schedule(&dev->stream_work, STREAM_RETRY);
	} else {
		/* The wanted state may have changed while the write was in flight */
		xiao_stream_changed(dev);
	}
}

void mds_client_stream_work(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct xiao *dev = CONTAINER_OF(dwork, struct xiao, stream_work);
	struct bt_conn *conn = NULL;
	struct link *link;

	xiao_lock();
	link = dev->link;
	if (link != NULL && link->mds.subscribed && !link->mds.write_in_flight) {
		int8_t want = xiao_stream_wanted(dev) ? MDS_EXPORT_ON : MDS_EXPORT_OFF;

		if (want != link->mds.stream_on) {
			link->mds.write_in_flight = true;
			link->mds.write_value = want;
			conn = bt_conn_ref(link->conn);
		}
	}
	xiao_unlock();

	if (conn == NULL) {
		return;
	}

	/* Not under the registry lock: it's a Bluetooth call */
	link->mds.write.func = export_write_cb;
	link->mds.write.handle = link->mds.export_handle;
	link->mds.write.offset = 0;
	link->mds.write.data = &link->mds.write_value;
	link->mds.write.length = sizeof(link->mds.write_value);

	int err = bt_gatt_write(conn, &link->mds.write);

	if (err) {
		if (err == -ENOMEM) {
			LOG_DBG("MDS stream write: no ATT request slot, retrying");
		} else {
			LOG_WRN("MDS stream write failed (err %d), retrying", err);
		}
		xiao_lock();
		link->mds.write_in_flight = false;
		xiao_unlock();
		/* Does nothing once the XIAO is disconnected (dev->link is NULL) */
		k_work_schedule(&dev->stream_work, STREAM_RETRY);
	}
	bt_conn_unref(conn);
}
