/* See secure_pairing.h. */

#include <zephyr/kernel.h>

#if defined(CONFIG_WEARABLE_SECURE_PAIRING)

#include "secure_pairing.h"

#include <errno.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/sys/printk.h>

#include "led_status.h"
#include "sonic_auth.h"
#include "wearable_creds.h"

#define FRAG_MORE    BIT(0)
#define FRAG_PENDING BIT(1)

enum state {
	IDLE,     /* waiting for M1 */
	RX,       /* receiving a message */
	BUSY,     /* processing it (reads answer "pending") */
	TX,       /* reply ready to be read */
	DONE,     /* M4 read: pairing may proceed */
	FAILED,   /* disconnecting */
};

static const char *const state_names[] = {"idle", "receiving", "working", "replying",
					  "done", "failed"};

K_THREAD_STACK_DEFINE(auth_stack, CONFIG_WEARABLE_SECURE_PAIRING_STACK_SIZE);
static struct k_work_q auth_q;

static K_MUTEX_DEFINE(lock);
static struct bt_conn *conn; /* the gateway in the handshake (ref held), or NULL */
static enum state state;
static bool first;           /* the message being received is M1 */
static struct sonic_auth ctx;
static struct sonic_auth_creds creds;
static struct bt_le_oob local_oob;
static uint8_t rx[SONIC_AUTH_MSG_MAX];
static size_t rx_len;
static uint8_t tx[SONIC_AUTH_MSG_MAX];
static size_t tx_len, tx_pos;
static bool done_after_tx; /* the reply being read is M4 */
static char last_gateway[SONIC_AUTH_CN_MAX] = "(none)";

static void process_fn(struct k_work *work);
static K_WORK_DEFINE(process_work, process_fn);

/* With lock held */
static void reset(void)
{
	sonic_auth_free(&ctx);
	memset(&local_oob, 0, sizeof(local_oob));
	memset(rx, 0, sizeof(rx));
	memset(tx, 0, sizeof(tx));
	rx_len = tx_len = tx_pos = 0;
	done_after_tx = false;
	if (conn != NULL) {
		bt_conn_unref(conn);
		conn = NULL;
	}
	state = IDLE;
	/* Only a gateway that finished the handshake gets OOB pairing */
	bt_le_oob_set_sc_flag(false);
}

/* With lock held */
static void fail(const char *why, int err)
{
	printk("Secure pairing: gateway refused: %s (%d)\n", why, err);
	state = FAILED;
	led_status_failed();
	if (conn != NULL) {
		bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
	}
}

static void process_fn(struct k_work *work)
{
	size_t n;
	int rv;

	k_mutex_lock(&lock, K_FOREVER);
	if (conn == NULL || state != BUSY) {
		goto out;
	}
	if (first) {
		creds.ca = wearable_creds_pem(WEARABLE_CRED_GATEWAY_CA, &n);
		creds.ca_len = n;
		creds.cert = wearable_creds_pem(WEARABLE_CRED_CERT, &n);
		creds.cert_len = n;
		creds.key = wearable_creds_pem(WEARABLE_CRED_KEY, &n);
		creds.key_len = n;
		if (creds.ca == NULL || creds.cert == NULL || creds.key == NULL) {
			fail("not provisioned (\"auth cred\")", -ENOENT);
			goto out;
		}
		/* Fresh OOB data per connection; the stack is later given
		 * exactly what the gateway received
		 */
		rv = bt_le_oob_get_local(BT_ID_DEFAULT, &local_oob);
		if (rv) {
			fail("local OOB data failed", rv);
			goto out;
		}
		sonic_auth_init(&ctx, false, &creds, (const uint8_t *)&local_oob.le_sc_data);
	}
	rv = sonic_auth_process(&ctx, rx, rx_len, tx, sizeof(tx), &tx_len);
	rx_len = 0;
	if (rv < 0) {
		fail("handshake failed (certificate, signature or message)", rv);
		goto out;
	}
	if (rv == SONIC_AUTH_DONE) {
		strncpy(last_gateway, ctx.peer_cn, sizeof(last_gateway) - 1);
		printk("Secure pairing: gateway %s verified\n", ctx.peer_cn);
		done_after_tx = true;
		bt_le_oob_set_sc_flag(true);
	}
	tx_pos = 0;
	state = TX;
out:
	k_mutex_unlock(&lock);
}

static ssize_t write_auth(struct bt_conn *c, const struct bt_gatt_attr *attr, const void *buf,
			  uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *p = buf;
	ssize_t ret = len;

	if (offset != 0 || len < 1) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	k_mutex_lock(&lock, K_FOREVER);
	if (conn == NULL) {
		/* A new handshake */
		conn = bt_conn_ref(c);
		state = IDLE;
	} else if (conn != c) {
		ret = BT_GATT_ERR(BT_ATT_ERR_PREPARE_QUEUE_FULL); /* busy with another */
		goto out;
	}
	if (state == IDLE || state == TX) {
		/* A new message: M1 from IDLE; M3 after M2 was read */
		first = state == IDLE;
		rx_len = 0;
		state = RX;
	}
	if (state != RX) {
		ret = BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
		goto out;
	}
	if (rx_len + len - 1 > sizeof(rx)) {
		fail("message too long", -EMSGSIZE);
		ret = BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
		goto out;
	}
	memcpy(rx + rx_len, p + 1, len - 1);
	rx_len += len - 1;
	if (!(p[0] & FRAG_MORE)) {
		state = BUSY;
		k_work_submit_to_queue(&auth_q, &process_work);
	}
out:
	k_mutex_unlock(&lock);
	return ret;
}

static ssize_t read_auth(struct bt_conn *c, const struct bt_gatt_attr *attr, void *buf,
			 uint16_t len, uint16_t offset)
{
	uint8_t *out = buf;
	ssize_t ret;

	if (offset != 0 || len < 2) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	k_mutex_lock(&lock, K_FOREVER);
	if (conn != c || state != TX) {
		/* Nothing to read yet (or not this gateway's turn) */
		out[0] = FRAG_PENDING;
		ret = 1;
		goto out;
	}
	/* Stay below a full response (ATT MTU - 1), so the gateway doesn't
	 * continue with a Read Blob
	 */
	size_t room = MIN((size_t)len, bt_gatt_get_mtu(c) - 2) - 1;
	size_t chunk = MIN(room, tx_len - tx_pos);

	memcpy(out + 1, tx + tx_pos, chunk);
	tx_pos += chunk;
	out[0] = tx_pos < tx_len ? FRAG_MORE : 0;
	ret = chunk + 1;
	if (tx_pos == tx_len && done_after_tx) {
		state = DONE; /* M4 delivered: the gateway pairs next */
	}
out:
	k_mutex_unlock(&lock);
	return ret;
}

/* No security required: the handshake comes before pairing and protects itself */
BT_GATT_SERVICE_DEFINE(sonic_pairing_svc,
	BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_128(BT_UUID_SONIC_PAIRING_VAL)),
	BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(BT_UUID_SONIC_AUTH_VAL),
			       BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_READ | BT_GATT_PERM_WRITE, read_auth, write_auth, NULL),
);

void secure_pairing_oob_request(struct bt_conn *c, struct bt_conn_oob_info *info)
{
	const struct bt_le_oob_sc_data *local = NULL;
	const struct bt_le_oob_sc_data *remote = NULL;

	k_mutex_lock(&lock, K_FOREVER);
	if (c != conn || state != DONE || info->type != BT_CONN_OOB_LE_SC) {
		k_mutex_unlock(&lock);
		printk("Secure pairing: OOB pairing without a handshake refused\n");
		bt_conn_auth_cancel(c);
		return;
	}
	if (info->lesc.oob_config != BT_CONN_OOB_REMOTE_ONLY) {
		local = &local_oob.le_sc_data;
	}
	if (info->lesc.oob_config != BT_CONN_OOB_LOCAL_ONLY) {
		remote = (const struct bt_le_oob_sc_data *)ctx.peer_oob;
	}
	int err = bt_le_oob_set_sc_data(c, local, remote);

	k_mutex_unlock(&lock);
	if (err) {
		printk("Secure pairing: setting OOB data failed (%d)\n", err);
	}
}

bool secure_pairing_trusted(struct bt_conn *c)
{
	struct bt_conn_info info;
	bool ok;

	if (bt_conn_get_info(c, &info) != 0 || info.security.level < BT_SECURITY_L4 ||
	    !(info.security.flags & BT_SECURITY_FLAG_OOB)) {
		return false;
	}
	k_mutex_lock(&lock, K_FOREVER);
	ok = c == conn && state == DONE;
	k_mutex_unlock(&lock);
	return ok;
}

const char *secure_pairing_state(void)
{
	return state_names[state];
}

const char *secure_pairing_last_gateway(void)
{
	return last_gateway;
}

static void security_changed(struct bt_conn *c, bt_security_t level, enum bt_security_err err)
{
	k_mutex_lock(&lock, K_FOREVER);
	if (c == conn && state == DONE) {
		/* Paired (or failed): OOB data is single-use either way */
		bt_le_oob_set_sc_flag(false);
		sonic_auth_free(&ctx);
		memset(&local_oob, 0, sizeof(local_oob));
		if (err || level < BT_SECURITY_L4) {
			fail("pairing failed", err);
		} else {
			printk("Secure pairing: paired with gateway %s (level 4)\n", last_gateway);
		}
	}
	k_mutex_unlock(&lock);
}

static void disconnected(struct bt_conn *c, uint8_t reason)
{
	k_mutex_lock(&lock, K_FOREVER);
	if (c == conn) {
		reset();
	}
	k_mutex_unlock(&lock);
}

BT_CONN_CB_DEFINE(secure_pairing_callbacks) = {
	.disconnected = disconnected,
	.security_changed = security_changed,
};

void secure_pairing_init(void)
{
	const struct k_work_queue_config cfg = {.name = "auth"};

	k_work_queue_start(&auth_q, auth_stack, K_THREAD_STACK_SIZEOF(auth_stack),
			   CONFIG_WEARABLE_SECURE_PAIRING_PRIORITY, &cfg);
	wearable_creds_init();
	k_mutex_lock(&lock, K_FOREVER);
	reset();
	k_mutex_unlock(&lock);
}

#endif /* CONFIG_WEARABLE_SECURE_PAIRING */
