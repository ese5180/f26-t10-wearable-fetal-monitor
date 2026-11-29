/* See fhr.h. */

#include "fhr.h"
#include "doppler.h"

#include <errno.h>
#include <string.h>
#include <time.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/printk.h>
#include <memfault/metrics/metrics.h>

#include "fhr_ledger.h"
#include "fhr_wire.h"

#if defined(CONFIG_WEARABLE_SECURE_PAIRING)
#include <mbedtls/pk.h>
#include <psa/crypto.h>
#include "wearable_creds.h"
/* Only a level 4 link (secure pairing) may subscribe or acknowledge */
#define FHR_PERM_WRITE BT_GATT_PERM_WRITE_AUTHEN
#else
#define FHR_PERM_WRITE BT_GATT_PERM_WRITE_ENCRYPT
#endif

/* Whole batches, so a resent batch is the same batch. The buffer has one
 * batch more than the ledger keeps, for the batch being filled.
 */
#define CAP     ROUND_DOWN(CONFIG_WEARABLE_FHR_BUFFER_SECS, FHR_BATCH_LEN)
#define BUF_LEN (CAP + FHR_BATCH_LEN)
#define VALID_AFTER_MS 1672531200000LL /* 2023-01-01: the clock was set */
#define RETRY_MS 100

K_THREAD_STACK_DEFINE(fhr_stack, CONFIG_WEARABLE_FHR_STACK_SIZE);
static struct k_work_q fhr_q;

static K_MUTEX_DEFINE(lock);
static uint8_t buf[BUF_LEN]; /* reading seq is at buf[seq % BUF_LEN] */
static uint32_t produced;    /* readings taken since boot */
static struct fhr_ledger ledger; /* which batches the engine has, what goes next */
static uint8_t acked_bits[FHR_LEDGER_BITMAP_BYTES(CAP / FHR_BATCH_LEN)];
static uint8_t sent_bits[FHR_LEDGER_BITMAP_BYTES(CAP / FHR_BATCH_LEN)];
static bool subscribed;
static int64_t start_uptime_ms; /* uptime of reading 0 */
static int64_t offset_ms;       /* Unix ms - uptime ms, fixed at the first clock sync */
static bool have_time;

#if defined(CONFIG_WEARABLE_SECURE_PAIRING)
static mbedtls_pk_context pk;
static bool have_key;
#endif

static void sample_fn(struct k_work *work);
static void send_fn(struct k_work *work);
static K_WORK_DEFINE(sample_work, sample_fn);
static K_WORK_DELAYABLE_DEFINE(send_work, send_fn);

static void tick(struct k_timer *t)
{
	k_work_submit_to_queue(&fhr_q, &sample_work);
}
static K_TIMER_DEFINE(timer, tick, NULL);

/* ---- GATT service ---- */

static void ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	k_mutex_lock(&lock, K_FOREVER);
	subscribed = value == BT_GATT_CCC_NOTIFY;
	if (subscribed) {
		/* A new gateway (or the same one again): resend everything it
		 * hasn't acknowledged; the engine drops what it already has
		 */
		fhr_ledger_resend_all(&ledger, k_uptime_get());
	}
	uint32_t waiting = ledger.unacked * FHR_BATCH_LEN;

	k_mutex_unlock(&lock);
	printk("FHR: gateway %s (%u readings waiting)\n", subscribed ? "subscribed" : "gone",
	       waiting);
	if (subscribed) {
		k_work_reschedule_for_queue(&fhr_q, &send_work, K_NO_WAIT);
	}
}

static ssize_t write_ctrl(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *data,
			  uint16_t len, uint16_t offset, uint8_t flags)
{
	struct fhr_range r[FHR_ACK_RANGES_MAX];
	bool cumulative;
	size_t n;

	if (offset != 0 || !fhr_wire_parse_ctrl(data, len, r, &n, &cumulative)) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}
	k_mutex_lock(&lock, K_FOREVER);
	/* The ledger ignores readings it doesn't keep (or never took) */
	if (cumulative) {
		fhr_ledger_ack_before(&ledger, r[0].seq, k_uptime_get());
	} else {
		for (size_t i = 0; i < n; i++) {
			fhr_ledger_ack(&ledger, r[i].seq, r[i].count, k_uptime_get());
		}
	}
	k_mutex_unlock(&lock);
	k_work_reschedule_for_queue(&fhr_q, &send_work, K_NO_WAIT); /* window moved */
	return len;
}

BT_GATT_SERVICE_DEFINE(fhr_svc,
	BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_128(BT_UUID_SONIC_FHR_VAL)),
	BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(BT_UUID_SONIC_FHR_DATA_VAL),
			       BT_GATT_CHRC_NOTIFY, BT_GATT_PERM_NONE, NULL, NULL, NULL),
	BT_GATT_CCC(ccc_changed, BT_GATT_PERM_READ | FHR_PERM_WRITE),
	BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(BT_UUID_SONIC_FHR_CTRL_VAL),
			       BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
			       FHR_PERM_WRITE, NULL, write_ctrl, NULL),
);

/* ---- Readings (fhr_q) ---- */

/* Simulated until the ultrasound sensor is connected */
static uint8_t measure(void)
{
#if defined(CONFIG_WEARABLE_DOPPLER)
	return doppler_measure();
#else
	static uint8_t bpm = 90;

	bpm = bpm >= 159 ? 90 : bpm + 1;
	return bpm;
#endif
}

static void sample_fn(struct k_work *work)
{
	uint8_t bpm = measure();
	struct timespec ts;

	(void)MEMFAULT_METRIC_SET_UNSIGNED(heart_rate_bpm, bpm);

	k_mutex_lock(&lock, K_FOREVER);
	if (!have_time && sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0) {
		int64_t now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;

		if (now > VALID_AFTER_MS) {
			/* Fixed from now on, so every resend of a reading has the
			 * same time (the engine matches resends by time)
			 */
			offset_ms = now - k_uptime_get();
			have_time = true;
		}
	}
	buf[produced % BUF_LEN] = bpm;
	produced++;
	bool batch_ready = produced % FHR_BATCH_LEN == 0;

	if (batch_ready) {
		fhr_ledger_batch_done(&ledger); /* full: the oldest batch goes */
	}
	k_mutex_unlock(&lock);

	if (batch_ready) {
		k_work_reschedule_for_queue(&fhr_q, &send_work, K_NO_WAIT);
	}
}

#if defined(CONFIG_WEARABLE_SECURE_PAIRING)
static void sign(struct fhr_batch *b)
{
	uint8_t msg[sizeof(FHR_SIGN_LABEL) - 1 + FHR_BODY_MAX];
	uint8_t digest[32];
	size_t hlen, sig_len = 0;
	size_t n = sizeof(FHR_SIGN_LABEL) - 1;

	b->sig_len = 0;
	if (!have_key) {
		return;
	}
	memcpy(msg, FHR_SIGN_LABEL, n);
	n += fhr_wire_body(b, msg + n);
	if (psa_hash_compute(PSA_ALG_SHA_256, msg, n, digest, sizeof(digest), &hlen) !=
		    PSA_SUCCESS ||
	    mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, digest, sizeof(digest), b->sig,
			    sizeof(b->sig), &sig_len) != 0 ||
	    sig_len > FHR_SIG_MAX) {
		printk("FHR: signing failed, batch %u sent unsigned\n", b->seq);
		return;
	}
	b->sig_len = (uint8_t)sig_len;
}
#endif

/* Live batch first, then the backlog newest first (fhr_ledger.h). Runs when a
 * batch completes, on (re)subscription and on each acknowledgement.
 */
static void send_fn(struct k_work *work)
{
	const struct bt_gatt_attr *attr = &fhr_svc.attrs[1];
	struct fhr_batch b;
	uint8_t msg[FHR_MSG_MAX];
	uint32_t k;

	for (;;) {
		k_mutex_lock(&lock, K_FOREVER);
		if (!subscribed || !have_time ||
		    !fhr_ledger_next(&ledger, k_uptime_get(), &k)) {
			k_mutex_unlock(&lock);
			return; /* nothing to send, or wait for acknowledgements */
		}
		memset(&b, 0, sizeof(b));
		b.seq = k * FHR_BATCH_LEN;
		b.t0_ms = offset_ms + start_uptime_ms + (int64_t)b.seq * FHR_DT_MS;
		b.dt_ms = FHR_DT_MS;
		b.n = FHR_BATCH_LEN;
		for (int i = 0; i < FHR_BATCH_LEN; i++) {
			b.v[i] = buf[(b.seq + i) % BUF_LEN];
		}
		k_mutex_unlock(&lock);

#if defined(CONFIG_WEARABLE_SECURE_PAIRING)
		sign(&b);
#endif
		size_t len = fhr_wire_encode(&b, msg);
		int err = bt_gatt_notify(NULL, attr, msg, len);

		if (err) {
			/* Out of buffers, or the gateway just left: try again */
			k_work_reschedule_for_queue(&fhr_q, &send_work, K_MSEC(RETRY_MS));
			return;
		}
		k_mutex_lock(&lock, K_FOREVER);
		fhr_ledger_sent(&ledger, k, k_uptime_get());
		k_mutex_unlock(&lock);
	}
}

/* ---- Interface ---- */

bool fhr_streaming(void)
{
	return subscribed;
}

void fhr_get_stats(struct fhr_stats *s)
{
	k_mutex_lock(&lock, K_FOREVER);
	s->produced = produced;
	s->waiting = ledger.unacked * FHR_BATCH_LEN + produced % FHR_BATCH_LEN;
	s->in_flight = ledger.in_flight * FHR_BATCH_LEN;
	s->dropped = ledger.dropped;
	s->have_time = have_time;
#if defined(CONFIG_WEARABLE_SECURE_PAIRING)
	s->signing = have_key;
#else
	s->signing = false;
#endif
	k_mutex_unlock(&lock);
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	k_mutex_lock(&lock, K_FOREVER);
	subscribed = false;
	k_mutex_unlock(&lock);
}

BT_CONN_CB_DEFINE(fhr_conn_callbacks) = {
	.disconnected = disconnected,
};

void fhr_init(void)
{
	const struct k_work_queue_config cfg = {.name = "fhr"};
#if defined(CONFIG_WEARABLE_DOPPLER)
	int doppler_err = doppler_init();
	if (doppler_err) printk("Doppler init failed: %d\n", doppler_err);
#endif

#if defined(CONFIG_WEARABLE_SECURE_PAIRING)
	size_t len;
	const char *key = wearable_creds_pem(WEARABLE_CRED_KEY, &len);

	mbedtls_pk_init(&pk);
	have_key = key != NULL &&
		   mbedtls_pk_parse_key(&pk, (const uint8_t *)key, len, NULL, 0) == 0;
	printk("FHR: readings %s\n", have_key ? "signed with the wearable key"
					      : "UNSIGNED (no wearable key: \"auth cred\")");
#endif
	k_work_queue_start(&fhr_q, fhr_stack, K_THREAD_STACK_SIZEOF(fhr_stack),
			   CONFIG_WEARABLE_FHR_PRIORITY, &cfg);
	fhr_ledger_init(&ledger, CAP / FHR_BATCH_LEN, acked_bits, sent_bits);
	start_uptime_ms = k_uptime_get() + FHR_DT_MS;
	k_timer_start(&timer, K_MSEC(FHR_DT_MS), K_MSEC(FHR_DT_MS));
}

#if defined(CONFIG_SHELL)
#include <zephyr/shell/shell.h>

static int cmd_fhr(const struct shell *sh, size_t argc, char **argv)
{
	struct fhr_stats s;

	fhr_get_stats(&s);
	shell_print(sh, "Readings taken %u, sent and awaiting acknowledgement %u, dropped %u",
		    s.produced, s.in_flight, s.dropped);
	shell_print(sh, "Waiting for the engine: %u of %u readings (buffer holds %u h %02u min)",
		    s.waiting, (unsigned)CAP, (unsigned)(CAP / 3600), (unsigned)(CAP % 3600 / 60));
	shell_print(sh, "Clock %s, signing %s, gateway %s", s.have_time ? "set" : "not set yet",
		    s.signing ? "on" : "off", fhr_streaming() ? "subscribed" : "none");
	return 0;
}

SHELL_CMD_REGISTER(fhr, NULL, "Fetal heart rate buffer status", cmd_fhr);
#endif
