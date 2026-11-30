/*
 * See central.h. Every callback here runs on the Bluetooth RX thread, so
 * the links array needs no locking of its own. Other threads only reach a
 * link through its XIAO record (dev->link, under xiao_lock()).
 */

#include "central.h"

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/logging/log.h>
#include <bluetooth/gatt_dm.h>
#include <bluetooth/services/dfu_smp.h>
#include <bluetooth/services/mds.h>

#include "fhr_wire.h"
#include "link.h"
#include "secure_pairing.h"
#include "../xiao/xiao.h"
#include "../xiao/xiao_ota.h"

LOG_MODULE_REGISTER(central, LOG_LEVEL_INF);

static const struct bt_uuid_128 mds_uuid = BT_UUID_INIT_128(BT_UUID_MDS_VAL);
static const struct bt_uuid_128 fhr_uuid = BT_UUID_INIT_128(BT_UUID_SONIC_FHR_VAL);
static const struct bt_uuid_128 smp_uuid = BT_UUID_INIT_128(BT_UUID_DFU_SMP_SERVICE_VAL);

static struct link links[CONFIG_GATEWAY_MAX_XIAOS];
static bool scanning;
static bool creating; /* a connection is being created (scanning is stopped) */

static void scan_update(void);
static void discovery_next(void);

/* After a failed connection create, pause scanning briefly instead of
 * retrying on every advertisement. (A dropped link's connection object is
 * freed only after disconnected(), so scanning restarts from recycled(),
 * not from there; this is the fallback.)
 */
#define CREATE_RETRY_MS 1000
static int64_t create_retry_at;
static void create_retry_fn(struct k_work *work)
{
	scan_update();
}
static K_WORK_DELAYABLE_DEFINE(create_retry_work, create_retry_fn);

/* ---- Links ---- */

static struct link *link_by_conn(struct bt_conn *conn)
{
	for (size_t i = 0; i < ARRAY_SIZE(links); i++) {
		if (links[i].step != LINK_FREE && links[i].conn == conn) {
			return &links[i];
		}
	}
	return NULL;
}

static struct link *link_alloc(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(links); i++) {
		if (links[i].step == LINK_FREE) {
			return &links[i];
		}
	}
	return NULL;
}

static void link_drop(struct link *link, const char *why)
{
	LOG_WRN("Dropping %s: %s", bt_conn_dst_str(link->conn), why);
	bt_conn_disconnect(link->conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

/* ---- Scanning ---- */

/* Whether a scanned device's advertising data lists our fetal heart rate
 * service UUID, which is how the gateway recognizes a XIAO of ours (not the
 * MDS UUID: other teams' peripheral_mds-based devices advertise that too).
 * (The gateway itself never advertises.)
 */
static bool adv_has_fhr_uuid(struct net_buf_simple *ad)
{
	struct net_buf_simple_state state;
	bool found = false;

	net_buf_simple_save(ad, &state);
	while (ad->len > 1 && !found) {
		uint8_t len = net_buf_simple_pull_u8(ad);

		if (len == 0 || len > ad->len) {
			break;
		}
		uint8_t type = net_buf_simple_pull_u8(ad);
		const uint8_t *data = net_buf_simple_pull_mem(ad, len - 1);

		if (type != BT_DATA_UUID128_ALL && type != BT_DATA_UUID128_SOME) {
			continue;
		}
		for (uint8_t i = 0; i + 16 <= len - 1; i += 16) {
			struct bt_uuid_128 uuid;

			bt_uuid_create(&uuid.uuid, &data[i], 16);
			if (bt_uuid_cmp(&uuid.uuid, &fhr_uuid.uuid) == 0) {
				found = true;
			}
		}
	}
	net_buf_simple_restore(ad, &state);
	return found;
}

/* -ENOMEM from a create: list the connection objects in use, to see which
 * one holds the slot (state, and whether a link still owns it)
 */
static void log_conn(struct bt_conn *conn, void *data)
{
	static const char *const states[] = {"disconnected", "connecting", "connected",
					     "disconnecting"};
	struct bt_conn_info info;
	const char *state = "?";

	if (bt_conn_get_info(conn, &info) == 0 && info.state < ARRAY_SIZE(states)) {
		state = states[info.state];
	}
	LOG_WRN("  conn %s: %s, %s", bt_conn_dst_str(conn), state,
		link_by_conn(conn) != NULL ? "has a link" : "no link");
}

static void device_found(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
			 struct net_buf_simple *ad)
{
	struct bt_conn *existing;
	struct link *link;
	int err;

	if (type != BT_GAP_ADV_TYPE_ADV_IND || creating || !adv_has_fhr_uuid(ad)) {
		return;
	}

	existing = bt_conn_lookup_addr_le(BT_ID_DEFAULT, addr);
	if (existing != NULL) {
		bt_conn_unref(existing);
		return;
	}

	link = link_alloc();
	if (link == NULL) {
		return;
	}

	/* Zephyr can't create a connection while scanning */
	bt_le_scan_stop();
	scanning = false;

	err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, BT_LE_CONN_PARAM_DEFAULT,
				&link->conn);
	if (err) {
		LOG_WRN("Create connection failed (err %d), retrying in %d ms", err,
			CREATE_RETRY_MS);
		if (err == -ENOMEM) {
			bt_conn_foreach(BT_CONN_TYPE_LE, log_conn, NULL);
		}
		link->conn = NULL;
		create_retry_at = k_uptime_get() + CREATE_RETRY_MS;
		k_work_reschedule(&create_retry_work, K_MSEC(CREATE_RETRY_MS));
		scan_update();
		return;
	}

	link->step = LINK_CONNECTING;
	creating = true;
}

/* Scan whenever there is room for another XIAO, nothing is connecting and
 * no failed create is waiting to be retried.
 */
static void scan_update(void)
{
	bool want = !creating && link_alloc() != NULL && k_uptime_get() >= create_retry_at;
	int err;

	if (want && !scanning) {
		err = bt_le_scan_start(BT_LE_SCAN_PASSIVE, device_found);
		if (err && err != -EALREADY) {
			LOG_ERR("Scan start failed (err %d)", err);
			return;
		}
		scanning = true;
	} else if (!want && scanning) {
		bt_le_scan_stop();
		scanning = false;
	}
}

/* ---- Discovery: MDS → identity → FHR → SMP, one link at a time ---- */

enum disc_stage { DISC_MDS, DISC_FHR, DISC_SMP };

static struct link *discovering; /* link whose discovery is running */
static enum disc_stage stage;

static void discovery_start_stage(struct link *link, enum disc_stage next);

static void discovery_fail(struct link *link, const char *why)
{
	discovering = NULL;
	link_drop(link, why);
	discovery_next();
}

/* ---- Subscriptions: FHR → SMP → MDS, one CCC write at a time ----
 *
 * Each step starts from the previous one's completion callback. ATT request
 * slots (CONFIG_BT_ATT_TX_COUNT) are shared by all connections, and writes
 * from Bluetooth callbacks don't wait for a free one, so firing all three at
 * once could fail with -ENOMEM while other XIAOs are busy.
 */

static void link_ready(struct link *link)
{
	link->step = LINK_READY;
	LOG_INF("XIAO %s ready", link->dev->id.serial);

	if (smp_bt_client_available(link)) {
		xiao_ota_device_ready(link->dev);
	}
}

static void mds_subscribed(struct link *link, int err)
{
	if (link->step != LINK_SUBSCRIBING) {
		return; /* disconnected meanwhile */
	}
	if (err) {
		/* Without MDS the link is useless; reconnecting retries it all */
		link_drop(link, "MDS subscribe failed");
		return;
	}
	link_ready(link);
}

static void subscribe_mds(struct link *link)
{
	if (mds_client_subscribe(link, mds_subscribed)) {
		link_drop(link, "MDS subscribe failed");
	}
}

static void smp_subscribed(struct link *link, int err)
{
	if (link->step != LINK_SUBSCRIBING) {
		return;
	}
	if (err) {
		LOG_WRN("%s: SMP subscribe failed, no updates on this connection",
			link->dev->id.serial);
	}
	subscribe_mds(link);
}

static void subscribe_smp(struct link *link)
{
	int err = smp_bt_client_subscribe(link, smp_subscribed);

	if (err == -ENOENT) {
		LOG_WRN("%s: no SMP service, updates disabled", link->dev->id.serial);
	} else if (err) {
		LOG_WRN("%s: SMP subscribe failed (%d), no updates on this connection",
			link->dev->id.serial, err);
	}
	if (err) {
		subscribe_mds(link);
	}
}

static void fhr_subscribed(struct link *link, int err)
{
	if (link->step != LINK_SUBSCRIBING) {
		return;
	}
	if (err) {
		LOG_WRN("%s: fetal heart rate subscribe failed", link->dev->id.serial);
	}
	subscribe_smp(link);
}

/* Discovery is done: start subscribing and let the next link discover. */
static void subscribe_all(struct link *link)
{
	int err;

	discovering = NULL;
	link->step = LINK_SUBSCRIBING;

	err = fhr_client_subscribe(link, fhr_subscribed);
	if (err == -ENOENT) {
		LOG_WRN("%s: no fetal heart rate service (old XIAO firmware?)", link->dev->id.serial);
	} else if (err) {
		LOG_WRN("%s: fetal heart rate subscribe failed (%d)", link->dev->id.serial, err);
	}
	if (err) {
		subscribe_smp(link);
	}

	discovery_next();
}

static void identity_done(struct link *link, int err)
{
	if (link != discovering) {
		return; /* disconnected meanwhile */
	}
	if (err) {
		discovery_fail(link, "MDS identity read failed");
		return;
	}

#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
	/* The serial the XIAO reports must be the one its certificate names */
	if (strcmp(link->mds.serial, link->cert_serial) != 0) {
		LOG_WRN("XIAO reports serial %s, certificate says %s", link->mds.serial,
			link->cert_serial);
		discovery_fail(link, "serial doesn't match certificate");
		return;
	}
#endif
	link->dev = xiao_on_connect(link, link->mds.serial, mds_client_project_key(link));
	if (link->dev == NULL) {
		discovery_fail(link, "no room in XIAO registry");
		return;
	}
	discovery_start_stage(link, DISC_FHR);
}

static void dm_completed(struct bt_gatt_dm *dm, void *context)
{
	struct link *link = context;
	int err;

	if (link != discovering) {
		bt_gatt_dm_data_release(dm); /* disconnected meanwhile */
		return;
	}

	switch (stage) {
	case DISC_MDS:
		err = mds_client_assign(link, dm);
		bt_gatt_dm_data_release(dm);
		if (err) {
			discovery_fail(link, "incomplete MDS");
			return;
		}
		err = mds_client_read_identity(link, identity_done);
		if (err) {
			discovery_fail(link, "MDS read failed");
		}
		break;
	case DISC_FHR:
		(void)fhr_client_assign(link, dm);
		bt_gatt_dm_data_release(dm);
		discovery_start_stage(link, DISC_SMP);
		break;
	case DISC_SMP:
		(void)smp_bt_client_assign(link, dm);
		bt_gatt_dm_data_release(dm);
		subscribe_all(link);
		break;
	}
}

static void dm_service_not_found(struct bt_conn *conn, void *context)
{
	struct link *link = context;

	if (link != discovering) {
		return;
	}

	switch (stage) {
	case DISC_MDS:
		discovery_fail(link, "no MDS");
		break;
	case DISC_FHR:
		discovery_start_stage(link, DISC_SMP);
		break;
	case DISC_SMP:
		subscribe_all(link);
		break;
	}
}

static void dm_error_found(struct bt_conn *conn, int err, void *context)
{
	if (context == discovering) {
		discovery_fail(context, "discovery error");
	}
}

static const struct bt_gatt_dm_cb dm_callbacks = {
	.completed = dm_completed,
	.service_not_found = dm_service_not_found,
	.error_found = dm_error_found,
};

static void discovery_start_stage(struct link *link, enum disc_stage next)
{
	const struct bt_uuid *uuid;

	switch (next) {
	case DISC_MDS:
		uuid = &mds_uuid.uuid;
		break;
	case DISC_FHR:
		uuid = &fhr_uuid.uuid;
		break;
	case DISC_SMP:
	default:
		uuid = &smp_uuid.uuid;
		break;
	}

	stage = next;
	int err = bt_gatt_dm_start(link->conn, uuid, &dm_callbacks, link);

	if (err) {
		discovery_fail(link, "discovery start failed");
	}
}

static void discovery_next(void)
{
	if (discovering != NULL) {
		return;
	}
	for (size_t i = 0; i < ARRAY_SIZE(links); i++) {
		if (links[i].step == LINK_WAIT_DISCOVERY) {
			discovering = &links[i];
#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
			/* Certificate handshake, then pairing (secure_pairing.h) */
			links[i].step = LINK_AUTH;
			if (secure_pairing_start(links[i].conn)) {
				discovery_fail(&links[i], "secure pairing failed to start");
			}
#else
			links[i].step = LINK_DISCOVERING;
			discovery_start_stage(&links[i], DISC_MDS);
#endif
			return;
		}
	}
}

#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
/* Pairing after the certificate handshake finished: discover at level 4. */
static void auth_paired(struct link *link, bt_security_t level, enum bt_security_err err)
{
	if (link != discovering) {
		return;
	}
	if (err || level < BT_SECURITY_L4 ||
	    !secure_pairing_peer_serial(link->conn, link->cert_serial,
					sizeof(link->cert_serial))) {
		discovery_fail(link, err ? bt_security_err_to_str(err) : "pairing below level 4");
		return;
	}
	LOG_INF("Paired with XIAO %s (certificate verified, level 4)", link->cert_serial);
	link->step = LINK_DISCOVERING;
	discovery_start_stage(link, DISC_MDS);
}
#endif

/* ---- Connection callbacks ---- */

static void mtu_exchanged(struct bt_conn *conn, uint8_t err, struct bt_gatt_exchange_params *params)
{
	struct link *link = CONTAINER_OF(params, struct link, mtu_params);

	if (err) {
		LOG_WRN("MTU exchange failed (err %u), continuing", err);
	}
	link->step = LINK_WAIT_DISCOVERY;
	discovery_next();
}

static void start_mtu_exchange(struct link *link)
{
	link->step = LINK_MTU;
	link->mtu_params.func = mtu_exchanged;
	if (bt_gatt_exchange_mtu(link->conn, &link->mtu_params)) {
		/* Already exchanged (e.g. by the XIAO) */
		mtu_exchanged(link->conn, 0, &link->mtu_params);
	}
}

static void connected(struct bt_conn *conn, uint8_t conn_err)
{
	struct link *link = link_by_conn(conn);

	if (link == NULL) {
		return;
	}
	creating = false;

	if (conn_err) {
		LOG_WRN("Connect to %s failed (%s)", bt_conn_dst_str(conn),
			bt_hci_err_to_str(conn_err));
		bt_conn_unref(link->conn);
		memset(link, 0, sizeof(*link));
		/* recycled() restarts scanning; the retry work is the fallback */
		k_work_reschedule(&create_retry_work, K_MSEC(CREATE_RETRY_MS));
		return;
	}

	LOG_INF("Connected: %s", bt_conn_dst_str(conn));

#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
	/* MTU first (the handshake's messages are long), then the certificate
	 * handshake and OOB pairing in discovery_next(), one link at a time
	 */
	start_mtu_exchange(link);
#else
	/* MDS characteristics require an encrypted link (Just Works pairing) */
	link->step = LINK_SECURING;
	if (bt_conn_set_security(conn, BT_SECURITY_L2)) {
		link_drop(link, "pairing failed to start");
	}
#endif
	scan_update();
}

static void security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
	struct link *link = link_by_conn(conn);

#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
	if (link != NULL && link->step == LINK_AUTH) {
		auth_paired(link, level, err);
	}
#else
	if (link == NULL || link->step != LINK_SECURING) {
		return;
	}
	if (err || level < BT_SECURITY_L2) {
		link_drop(link, bt_security_err_to_str(err));
		return;
	}
	start_mtu_exchange(link);
#endif
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	struct link *link = link_by_conn(conn);

	if (link == NULL) {
		return;
	}

	LOG_INF("Disconnected: %s (%s)", bt_conn_dst_str(conn), bt_hci_err_to_str(reason));

	if (link->dev != NULL) {
		/* The record (and its queued chunks) stays; only the link goes */
		xiao_on_disconnect(link->dev);
		xiao_ota_device_lost(link->dev);
	}
	smp_bt_client_link_lost(link);
#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
	secure_pairing_lost(conn);
#endif

	if (discovering == link) {
		discovering = NULL;
	}

	bt_conn_unref(link->conn);
	memset(link, 0, sizeof(*link));

	/* No scan_update() here: the stack still holds this connection object,
	 * so a XIAO found right away (e.g. one rebooting after an update) would
	 * fail with -ENOMEM. recycled() restarts scanning once it is freed;
	 * the retry work only in case that never comes.
	 */
	k_work_reschedule(&create_retry_work, K_MSEC(CREATE_RETRY_MS));
	discovery_next();
}

/* A connection object went back to the pool: room for another XIAO */
static void recycled(void)
{
	create_retry_at = 0;
	(void)k_work_cancel_delayable(&create_retry_work);
	scan_update();
}

BT_CONN_CB_DEFINE(central_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
	.security_changed = security_changed,
	.recycled = recycled,
};

int central_start(void)
{
#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
	secure_pairing_init();
#endif
	scan_update();
	return scanning ? 0 : -EIO;
}
