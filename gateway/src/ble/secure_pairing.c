/* See secure_pairing.h. */

#include <zephyr/kernel.h>

#if defined(CONFIG_GATEWAY_SECURE_PAIRING)

#include "secure_pairing.h"

#include <errno.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/logging/log.h>

#include "sonic_auth.h"
#include "../uplink/engine_creds.h"
#include "../uplink/vitals.h"

LOG_MODULE_REGISTER(secure_pairing, LOG_LEVEL_INF);

#define FRAG_MORE    BIT(0)
#define FRAG_PENDING BIT(1)
#define POLL_MS      40

static const struct bt_uuid_128 auth_uuid = BT_UUID_INIT_128(BT_UUID_SONIC_AUTH_VAL);

static K_MUTEX_DEFINE(lock);
static struct bt_conn *conn;  /* the link being authenticated (ref held), or NULL */
static bool authenticated;    /* handshake done, pairing requested */
static struct sonic_auth ctx;
static struct sonic_auth_creds creds;
static struct bt_le_oob local_oob;
static uint16_t handle;
static bool cert_claimed; /* the engine certificate slot is ours (vitals_cert_claim) */

static uint8_t msg[SONIC_AUTH_MSG_MAX]; /* outgoing message */
static size_t msg_len, msg_pos, frag_len;
static uint8_t rx[SONIC_AUTH_MSG_MAX];  /* incoming message */
static size_t rx_len;
static uint8_t frag[247]; /* largest ATT MTU (CONFIG_BT_L2CAP_TX_MTU) */
static struct bt_gatt_read_params rp;
static struct bt_gatt_write_params wp;

static void start_fn(struct k_work *work);
static void process_fn(struct k_work *work);
static void read_fn(struct k_work *work);
static K_WORK_DEFINE(start_work, start_fn);
static K_WORK_DEFINE(process_work, process_fn);
static K_WORK_DELAYABLE_DEFINE(read_work, read_fn);
static void timeout_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(timeout_work, timeout_fn);

static void fail(const char *why, int err)
{
	struct bt_conn *c = conn;

	LOG_WRN("XIAO refused: %s (%d)", why, err);
	if (c != NULL) {
		bt_conn_disconnect(c, BT_HCI_ERR_AUTH_FAIL); /* central.c cleans up */
	}
}

static void timeout_fn_locked(void)
{
	if (conn != NULL) {
		fail("timed out", -ETIMEDOUT);
	}
}

static void timeout_fn(struct k_work *work)
{
	k_mutex_lock(&lock, K_FOREVER);
	timeout_fn_locked();
	k_mutex_unlock(&lock);
}

/* ---- Sending a message: write fragments ---- */

static void send_fragment(void);

static void wrote(struct bt_conn *c, uint8_t err, struct bt_gatt_write_params *params)
{
	if (err) {
		fail("write failed", err);
		return;
	}
	msg_pos += frag_len;
	if (msg_pos < msg_len) {
		send_fragment();
		return;
	}
	/* Whole message sent: read the XIAO's reply */
	rx_len = 0;
	k_work_reschedule(&read_work, K_MSEC(POLL_MS));
}

static void send_fragment(void)
{
	size_t room = bt_gatt_get_mtu(conn) - 3 - 1; /* ATT write header, our flags */
	size_t left = msg_len - msg_pos;

	frag_len = MIN(left, MIN(room, sizeof(frag) - 1));
	frag[0] = left > frag_len ? FRAG_MORE : 0;
	memcpy(frag + 1, msg + msg_pos, frag_len);
	wp.handle = handle;
	wp.offset = 0;
	wp.data = frag;
	wp.length = frag_len + 1;
	wp.func = wrote;
	int err = bt_gatt_write(conn, &wp);

	if (err) {
		fail("write failed", err);
	}
}

/* ---- Receiving the reply: read fragments ---- */

static uint8_t got(struct bt_conn *c, uint8_t err, struct bt_gatt_read_params *params,
		   const void *data, uint16_t length)
{
	const uint8_t *p = data;

	if (err) {
		fail("read failed", err);
		return BT_GATT_ITER_STOP;
	}
	if (data == NULL || length < 1) {
		return BT_GATT_ITER_STOP;
	}
	if (p[0] & FRAG_PENDING) {
		/* The XIAO is still working on it (signing takes a moment) */
		k_work_reschedule(&read_work, K_MSEC(POLL_MS));
		return BT_GATT_ITER_STOP;
	}
	if (rx_len + length - 1 > sizeof(rx)) {
		fail("reply too long", -EMSGSIZE);
		return BT_GATT_ITER_STOP;
	}
	memcpy(rx + rx_len, p + 1, length - 1);
	rx_len += length - 1;
	if (p[0] & FRAG_MORE) {
		k_work_reschedule(&read_work, K_NO_WAIT);
	} else {
		k_work_submit(&process_work);
	}
	return BT_GATT_ITER_STOP;
}

static void read_fn_locked(void)
{
	if (conn == NULL) {
		return;
	}
	rp.func = got;
	rp.handle_count = 1;
	rp.single.handle = handle;
	rp.single.offset = 0;
	int err = bt_gatt_read(conn, &rp);

	if (err) {
		fail("read failed", err);
	}
}

static void read_fn(struct k_work *work)
{
	k_mutex_lock(&lock, K_FOREVER);
	read_fn_locked();
	k_mutex_unlock(&lock);
}

/* ---- Handshake steps (system work queue) ---- */

static void process_fn_locked(void)
{
	if (conn == NULL) {
		return;
	}
	int rv = sonic_auth_process(&ctx, rx, rx_len, msg, sizeof(msg), &msg_len);

	if (rv < 0) {
		fail("handshake failed (certificate, signature or message)", rv);
		return;
	}
	if (rv == SONIC_AUTH_DONE) {
		LOG_INF("XIAO %s proved its wearable certificate; pairing with OOB data",
			ctx.peer_cn);
		authenticated = true;
		if (cert_claimed) {
			vitals_cert_done(ctx.peer_cn, ctx.peer_cert_len);
			cert_claimed = false;
		}
		/* oob_data_request() then supplies both sides' OOB data */
		int err = bt_conn_set_security(conn, BT_SECURITY_L4);

		if (err) {
			fail("pairing failed to start", err);
		}
		return;
	}
	msg_pos = 0;
	send_fragment(); /* M3 */
}

static void process_fn(struct k_work *work)
{
	k_mutex_lock(&lock, K_FOREVER);
	process_fn_locked();
	k_mutex_unlock(&lock);
}

static uint8_t found_handle(struct bt_conn *c, uint8_t err, struct bt_gatt_read_params *params,
			    const void *data, uint16_t length)
{
	if (err || data == NULL) {
		if (handle == 0) {
			fail("XIAO has no secure pairing service (old firmware?)", err ? err : -ENOENT);
		}
		return BT_GATT_ITER_STOP;
	}
	handle = params->by_uuid.start_handle; /* read by UUID reports it here */
	msg_pos = 0;
	send_fragment(); /* M1, built in start_fn */
	return BT_GATT_ITER_STOP;
}

static void start_fn_locked(void)
{
	int err;

	if (conn == NULL) {
		return;
	}
	/* Fresh OOB data per connection; the stack must later be given exactly
	 * what the XIAO received
	 */
	err = bt_le_oob_get_local(BT_ID_DEFAULT, &local_oob);
	if (err) {
		fail("local OOB data failed", err);
		return;
	}
	sonic_auth_init(&ctx, true, &creds, (const uint8_t *)&local_oob.le_sc_data);
	/* The XIAO's certificate, to forward to the engine (vitals.h) */
	ctx.peer_cert = vitals_cert_claim();
	ctx.peer_cert_cap = ctx.peer_cert != NULL ? VITALS_CERT_MAX : 0;
	cert_claimed = ctx.peer_cert != NULL;
	err = sonic_auth_start(&ctx, msg, sizeof(msg), &msg_len);
	if (err) {
		fail("handshake start failed", err);
		return;
	}
	rp.func = found_handle;
	rp.handle_count = 0; /* read by UUID */
	rp.by_uuid.start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE;
	rp.by_uuid.end_handle = BT_ATT_LAST_ATTRIBUTE_HANDLE;
	rp.by_uuid.uuid = &auth_uuid.uuid;
	err = bt_gatt_read(conn, &rp);
	if (err) {
		fail("service lookup failed", err);
	}
}

static void start_fn(struct k_work *work)
{
	k_mutex_lock(&lock, K_FOREVER);
	start_fn_locked();
	k_mutex_unlock(&lock);
}

/* ---- Interface ---- */

int secure_pairing_start(struct bt_conn *c)
{
	size_t n;

	k_mutex_lock(&lock, K_FOREVER);
	if (conn != NULL) {
		k_mutex_unlock(&lock);
		return -EBUSY;
	}
	creds.ca = engine_creds_pem(ENGINE_CRED_WEARABLE_CA, &n);
	creds.ca_len = n;
	creds.cert = engine_creds_pem(ENGINE_CRED_CERT, &n);
	creds.cert_len = n;
	creds.key = engine_creds_pem(ENGINE_CRED_KEY, &n);
	creds.key_len = n;
	if (creds.ca == NULL || creds.cert == NULL || creds.key == NULL) {
		k_mutex_unlock(&lock);
		LOG_ERR("Can't pair: provision cert, key and wca (\"engine cred\")");
		return -ENOENT;
	}
	conn = bt_conn_ref(c);
	authenticated = false;
	handle = 0;
	k_mutex_unlock(&lock);
	k_work_submit(&start_work);
	k_work_reschedule(&timeout_work, K_SECONDS(CONFIG_GATEWAY_SECURE_PAIRING_TIMEOUT_SECS));
	return 0;
}

static void release(void)
{
	if (cert_claimed) {
		vitals_cert_done(NULL, 0); /* handshake failed: give the slot back */
		cert_claimed = false;
	}
	(void)k_work_cancel_delayable(&read_work);
	(void)k_work_cancel_delayable(&timeout_work);
	sonic_auth_free(&ctx);
	memset(&local_oob, 0, sizeof(local_oob));
	if (conn != NULL) {
		bt_conn_unref(conn);
		conn = NULL;
	}
	authenticated = false;
}

bool secure_pairing_peer_serial(struct bt_conn *c, char *buf, size_t size)
{
	bool ok = false;

	k_mutex_lock(&lock, K_FOREVER);
	if (conn == c && authenticated) {
		strncpy(buf, ctx.peer_cn, size - 1);
		buf[size - 1] = '\0';
		ok = true;
		release(); /* done with this link: the next may start */
	}
	k_mutex_unlock(&lock);
	return ok;
}

void secure_pairing_lost(struct bt_conn *c)
{
	k_mutex_lock(&lock, K_FOREVER);
	if (conn == c) {
		release();
	}
	k_mutex_unlock(&lock);
}

static void oob_data_request(struct bt_conn *c, struct bt_conn_oob_info *info)
{
	const struct bt_le_oob_sc_data *remote = NULL;

	k_mutex_lock(&lock, K_FOREVER);
	if (c != conn || !authenticated || info->type != BT_CONN_OOB_LE_SC) {
		k_mutex_unlock(&lock);
		/* No verified OOB data: pairing fails (no Just Works fallback) */
		LOG_WRN("Pairing without a completed handshake refused");
		bt_conn_auth_cancel(c);
		return;
	}
	const struct bt_le_oob_sc_data *local = NULL;

	/* Both sides normally have both; give the stack what it asks for */
	if (info->lesc.oob_config != BT_CONN_OOB_REMOTE_ONLY) {
		local = &local_oob.le_sc_data;
	}
	if (info->lesc.oob_config != BT_CONN_OOB_LOCAL_ONLY) {
		remote = (const struct bt_le_oob_sc_data *)ctx.peer_oob;
	}
	int err = bt_le_oob_set_sc_data(c, local, remote);

	k_mutex_unlock(&lock);
	if (err) {
		LOG_WRN("Setting OOB data failed (%d)", err);
	}
}

static struct bt_conn_auth_cb auth_callbacks = {
	.oob_data_request = oob_data_request,
};

void secure_pairing_init(void)
{
	if (bt_conn_auth_cb_register(&auth_callbacks)) {
		LOG_ERR("Registering pairing callbacks failed");
	}
	bt_le_oob_set_sc_flag(true);
	LOG_INF("Secure pairing: XIAOs must prove a wearable certificate");
}

#endif /* CONFIG_GATEWAY_SECURE_PAIRING */
