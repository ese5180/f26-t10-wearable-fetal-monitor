/* See vitals.h. */

#include "vitals.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <app_version.h>
#include <hw_id.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/sys/clock.h>

#include "../ble/fhr_client.h"
#include "engine_creds.h"
#include "uplink.h"
#include "vitals_json.h"
#include "../xiao/xiao.h"

LOG_MODULE_REGISTER(vitals, LOG_LEVEL_INF);

#define VALID_AFTER_MS   1672531200000LL /* 2023-01-01: clock was set */
#define RETRY_MIN_SECS   30
#define RETRY_MAX_SECS   600
#define IO_TIMEOUT_MS    15000
#define ROUNDS_PER_RUN   4 /* batches per run while catching up on a backlog */
#define OBS_TYPE         "fetal_heart_rate"

static struct k_spinlock lock; /* every XIAO's queue */

static char batch[CONFIG_GATEWAY_VITALS_BATCH_SIZE];
static size_t batch_len; /* 0: no batch waiting */
static uint32_t seq;
static char gw_serial[33];
static uint32_t retry_secs = RETRY_MIN_SECS;
static int last_status;
static bool warned_unconfigured;

/* The one wearable certificate slot (vitals_cert_claim()) */
enum cert_state { CERT_FREE, CERT_FILLING, CERT_PENDING, CERT_POSTING };
static struct {
	enum cert_state state;
	char serial[MFLT_ID_STR_MAX];
	uint8_t der[VITALS_CERT_MAX];
	size_t len;
} cert;

/* The POST being sent (or retried): what it acknowledges once the engine
 * accepts it. Entries and the count change under `lock` (the Bluetooth
 * thread checks it for repeats, vitals_record_batch()).
 */
static struct {
	char serial[MFLT_ID_STR_MAX];
	uint8_t count;
	struct fhr_range ranges[VITALS_QUEUE_LEN]; /* one per batch taken */
} inflight[XIAO_SLOTS];
static int inflight_count;
/* The batch being sent holds old readings: a XIAO is working through a backlog */
static bool catching_up;

static void vitals_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(vitals_work, vitals_fn);

static bool now_ms(int64_t *ms)
{
	struct timespec ts;

	if (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) != 0) {
		return false;
	}
	*ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	return *ms > VALID_AFTER_MS;
}

/* ---- Queues ---- */

/* Lock held: the POST being sent already carries dev's batch seq */
static bool in_post(const char *serial, uint32_t batch_seq)
{
	for (int i = 0; i < inflight_count; i++) {
		if (strcmp(inflight[i].serial, serial) != 0) {
			continue;
		}
		for (int j = 0; j < inflight[i].count; j++) {
			if (inflight[i].ranges[j].seq == batch_seq) {
				return true;
			}
		}
	}
	return false;
}

static void inflight_reset(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	inflight_count = 0;
	k_spin_unlock(&lock, key);
}

void vitals_queue_init(struct vitals_queue *q)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	q->count = 0;
	k_spin_unlock(&lock, key);
}

void vitals_record_batch(struct xiao *dev, const struct fhr_batch *b)
{
	if (dev == NULL) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct vitals_queue *q = &dev->vitals;
	bool full = false;

	/* A resend of a batch the gateway still has, queued or in the POST it
	 * is retrying (the XIAO resends what isn't acknowledged in 30 s, e.g.
	 * while the engine is unreachable): nothing to do
	 */
	for (int i = 0; i < q->count; i++) {
		if (q->b[i].seq == b->seq) {
			goto out;
		}
	}
	if (in_post(dev->id.serial, b->seq)) {
		goto out;
	}
	if (q->count < VITALS_QUEUE_LEN) {
		q->b[q->count++] = *b;
	} else {
		full = true; /* the XIAO's window should prevent this */
	}
out:
	k_spin_unlock(&lock, key);
	if (full) {
		LOG_WRN("%s: queue full (engine unreachable?), readings %u.. dropped; the XIAO resends them",
			dev->id.serial, b->seq);
	}
}

void vitals_clear(struct xiao *dev)
{
	if (dev != NULL) {
		vitals_queue_init(&dev->vitals);
	}
}

bool vitals_pending(struct xiao *dev)
{
	return dev->vitals.count > 0;
}

/*
 * Move up to max of dev's queued batches into out (in the order the XIAO
 * sent them: live first). Returns how many.
 */
static size_t take(struct xiao *dev, struct fhr_batch *out, size_t max)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct vitals_queue *q = &dev->vitals;
	size_t n = MIN((size_t)q->count, max);

	memcpy(out, q->b, n * sizeof(out[0]));
	memmove(q->b, q->b + n, (q->count - n) * sizeof(q->b[0]));
	q->count -= n;
	k_spin_unlock(&lock, key);
	return n;
}

/* ---- Batches (uplink thread) ---- */

/* Builds the next batch into batch[]. False: nothing to send. */
static bool build_batch(void)
{
	static struct fhr_batch taken[VITALS_QUEUE_LEN];
	struct vj w;
	struct xiao *dev;
	int64_t now;
	int pos = -1;

	if (!now_ms(&now)) {
		now = 0; /* the contract's "no time yet"; readings carry the XIAO's times */
	}
	inflight_reset();
	catching_up = false;
	vj_init(&w, batch, sizeof(batch));
	vj_batch_begin(&w, gw_serial, engine_boot_count(), seq + 1, APP_VERSION_STRING, now);

	while ((dev = xiao_pin_next(&pos)) != NULL) {
		size_t room = sizeof(batch) - w.len;
		size_t fits;
		size_t n;

		if (!vj_safe_token(dev->id.serial) || inflight_count == ARRAY_SIZE(inflight)) {
			xiao_unpin(dev);
			continue;
		}
		if (room <= vj_device_max(1) + 8) { /* + closing "]}" */
			xiao_unpin(dev); /* full: the rest goes in the next batch */
			break;
		}
		fits = (room - 8 - vj_device_max(0)) / vj_fhr_batch_max();
		n = take(dev, taken, MIN(fits, ARRAY_SIZE(taken)));
		if (n > 0) {
			const char *fw = dev->id.ota_info_valid && vj_safe_token(dev->id.sw_version)
						 ? dev->id.sw_version
						 : NULL;

			vj_device_begin(&w, dev->id.serial, fw);
			for (size_t i = 0; i < n; i++) {
				vj_fhr_batch(&w, OBS_TYPE, &taken[i]);
			}
			/* Behind: the XIAO filled the window it allows a backlog
			 * (live data alone is 2 batches per round), or the
			 * readings are old. The oldest batch is the last one sent.
			 */
			int64_t end_ms = INT64_MAX;

			for (size_t i = 0; i < n; i++) {
				end_ms = MIN(end_ms, taken[i].t0_ms +
							     (int64_t)taken[i].n * taken[i].dt_ms);
			}
			if (n >= VITALS_QUEUE_LEN - 1 ||
			    (now != 0 && now - end_ms > CONFIG_GATEWAY_VITALS_CATCHUP_AGE_SECS * 1000LL)) {
				catching_up = true;
			}
			vj_device_end(&w);
			/* Filled first, then counted under the lock, so the
			 * Bluetooth thread only sees complete entries
			 */
			strncpy(inflight[inflight_count].serial, dev->id.serial,
				sizeof(inflight[0].serial) - 1);
			for (size_t i = 0; i < n; i++) {
				inflight[inflight_count].ranges[i].seq = taken[i].seq;
				inflight[inflight_count].ranges[i].count = taken[i].n;
			}
			inflight[inflight_count].count = n;
			k_spinlock_key_t key = k_spin_lock(&lock);

			inflight_count++;
			k_spin_unlock(&lock, key);
		}
		xiao_unpin(dev);
	}

	if (w.devices == 0) {
		return false;
	}
	batch_len = vj_batch_end(&w);
	if (batch_len == 0) {
		/* Can't happen with the size checks above; never send a cut batch.
		 * Nothing is acknowledged, so the XIAOs resend.
		 */
		LOG_ERR("Batch overflowed, %d devices' readings resent later", w.devices);
		inflight_reset();
		return false;
	}
	seq++;
	return true;
}

/* The engine has the POST's readings (or will never take them): free them on the XIAOs. */
static void acknowledge(void)
{
	struct xiao *dev;

	for (int i = 0; i < inflight_count; i++) {
		int pos = -1;

		while ((dev = xiao_pin_next(&pos)) != NULL) {
			if (strcmp(dev->id.serial, inflight[i].serial) == 0) {
				fhr_client_ack(dev, inflight[i].ranges, inflight[i].count);
			}
			xiao_unpin(dev);
		}
	}
	inflight_reset();
}

static int send_all(int fd, const char *data, size_t len)
{
	while (len > 0) {
		ssize_t n = zsock_send(fd, data, len, 0);

		if (n < 0) {
			return -errno;
		}
		data += n;
		len -= n;
	}
	return 0;
}

/* POST len bytes of JSON at body to the engine's path. Returns the HTTP status, or -errno. */
static int post_json(const char *path, const char *body, size_t len)
{
	static const sec_tag_t tags[] = {CONFIG_GATEWAY_ENGINE_SEC_TAG};
	struct zsock_addrinfo hints = {.ai_family = NET_AF_INET, .ai_socktype = NET_SOCK_STREAM};
	struct zsock_addrinfo *ai = NULL;
	struct zsock_timeval tv = {.tv_sec = IO_TIMEOUT_MS / 1000};
	int verify = ZSOCK_TLS_PEER_VERIFY_REQUIRED;
	char port[8];
	char head[192];
	char resp[64];
	size_t got = 0;
	int fd = -1;
	int rv;

	snprintf(port, sizeof(port), "%d", CONFIG_GATEWAY_ENGINE_PORT);
	rv = zsock_getaddrinfo(CONFIG_GATEWAY_ENGINE_HOST, port, &hints, &ai);
	if (rv != 0 || ai == NULL) {
		LOG_WRN("Engine %s: address lookup failed (%d)", CONFIG_GATEWAY_ENGINE_HOST, rv);
		return -EHOSTUNREACH;
	}

	fd = zsock_socket(ai->ai_family, NET_SOCK_STREAM, NET_IPPROTO_TLS_1_2);
	if (fd < 0) {
		rv = -errno;
		goto out;
	}
	/* The engine's certificate must chain to our server CA and name the
	 * configured host; we present the gateway's certificate.
	 */
	if (zsock_setsockopt(fd, ZSOCK_SOL_TLS, ZSOCK_TLS_SEC_TAG_LIST, tags, sizeof(tags)) ||
	    zsock_setsockopt(fd, ZSOCK_SOL_TLS, ZSOCK_TLS_HOSTNAME, CONFIG_GATEWAY_ENGINE_HOST,
			     strlen(CONFIG_GATEWAY_ENGINE_HOST)) ||
	    zsock_setsockopt(fd, ZSOCK_SOL_TLS, ZSOCK_TLS_PEER_VERIFY, &verify, sizeof(verify)) ||
	    zsock_setsockopt(fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVTIMEO, &tv, sizeof(tv)) ||
	    zsock_setsockopt(fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_SNDTIMEO, &tv, sizeof(tv))) {
		rv = -errno;
		goto out;
	}
	if (zsock_connect(fd, ai->ai_addr, ai->ai_addrlen) != 0) {
		rv = -errno; /* includes TLS handshake failures */
		goto out;
	}

	snprintf(head, sizeof(head),
		 "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
		 "Content-Length: %u\r\nConnection: close\r\n\r\n",
		 path, CONFIG_GATEWAY_ENGINE_HOST, (unsigned)len);
	rv = send_all(fd, head, strlen(head));
	if (rv == 0) {
		rv = send_all(fd, body, len);
	}
	if (rv != 0) {
		goto out;
	}

	/* Only the status line matters: "HTTP/1.1 202 Accepted" */
	while (got < sizeof(resp) - 1) {
		ssize_t n = zsock_recv(fd, resp + got, sizeof(resp) - 1 - got, 0);

		if (n <= 0) {
			break;
		}
		got += n;
		resp[got] = '\0';
		if (strchr(resp, '\n') != NULL) {
			break;
		}
	}
	resp[got] = '\0';
	rv = (got > 12 && strncmp(resp, "HTTP/1.", 7) == 0) ? atoi(resp + 9) : -EBADMSG;

out:
	if (fd >= 0) {
		zsock_close(fd);
	}
	zsock_freeaddrinfo(ai);
	return rv;
}

/* ---- Wearable certificates ---- */

uint8_t *vitals_cert_claim(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint8_t *slot = NULL;

	/* A certificate still waiting to be posted gives way: its XIAO sends
	 * it again on its next connection
	 */
	if (cert.state == CERT_FREE || cert.state == CERT_PENDING) {
		cert.state = CERT_FILLING;
		cert.len = 0;
		slot = cert.der;
	}
	k_spin_unlock(&lock, key);
	return slot;
}

void vitals_cert_done(const char *serial, size_t len)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	bool post = false;

	if (cert.state == CERT_FILLING) {
		if (len > 0 && len <= sizeof(cert.der) && serial != NULL && vj_safe_token(serial)) {
			strncpy(cert.serial, serial, sizeof(cert.serial) - 1);
			cert.serial[sizeof(cert.serial) - 1] = '\0';
			cert.len = len;
			cert.state = CERT_PENDING;
			post = true;
		} else {
			cert.state = CERT_FREE;
		}
	}
	k_spin_unlock(&lock, key);
	if (post) {
		/* Now, not at the next round: before the XIAO's first readings */
		uplink_schedule(&vitals_work, K_NO_WAIT);
	}
}

/* Post a waiting certificate. 0: none waiting, or done with it; else the
 * engine is unreachable (keep it, *next set to retry).
 */
static int post_cert(k_timeout_t *next)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	if (cert.state != CERT_PENDING) {
		k_spin_unlock(&lock, key);
		return 0;
	}
	cert.state = CERT_POSTING; /* the handshake can't refill it meanwhile */
	k_spin_unlock(&lock, key);

	size_t len = vj_wearable_cert(batch, sizeof(batch), cert.serial, cert.der, cert.len);
	int status = len ? post_json(CONFIG_GATEWAY_ENGINE_WEARABLES_PATH, batch, len) : -ENOMEM;
	bool done = (status >= 200 && status < 300) || status == 400 || status == 413 ||
		    status == 422 || status == -ENOMEM;

	if (status >= 200 && status < 300) {
		LOG_INF("Engine has XIAO %s's certificate", cert.serial);
	} else if (done) {
		LOG_ERR("Engine refused XIAO %s's certificate (%d)", cert.serial, status);
	} else {
		LOG_WRN("XIAO %s's certificate not sent (%d), retrying in %u s", cert.serial,
			status, retry_secs);
		*next = K_SECONDS(retry_secs);
		retry_secs = MIN(retry_secs * 2, RETRY_MAX_SECS);
	}
	last_status = status;
	key = k_spin_lock(&lock);
	cert.state = done ? CERT_FREE : CERT_PENDING;
	k_spin_unlock(&lock, key);
	return done ? 0 : status;
}

static void vitals_fn(struct k_work *work)
{
	k_timeout_t next = K_SECONDS(CONFIG_GATEWAY_VITALS_PERIOD_SECS);

	if (strlen(CONFIG_GATEWAY_ENGINE_HOST) == 0 || !engine_creds_ready() || gw_serial[0] == 0) {
		if (!warned_unconfigured) {
			warned_unconfigured = true;
			LOG_WRN("Not sending to the engine: %s",
				strlen(CONFIG_GATEWAY_ENGINE_HOST) == 0 ? "CONFIG_GATEWAY_ENGINE_HOST unset"
				: gw_serial[0] == 0                     ? "no gateway serial"
									: "credentials missing");
		}
		/* Nothing is acknowledged, so the XIAOs keep their readings;
		 * empty the queues so they don't hold XIAO records
		 */
		if (batch_len == 0) {
			(void)build_batch();
			batch_len = 0;
			inflight_reset();
		}
		goto reschedule;
	}
	if (!uplink_online()) {
		goto reschedule;
	}

	/* A new XIAO's certificate first, so the engine can check its readings.
	 * Built in batch[], which is free while no batch waits.
	 */
	if (batch_len == 0 && post_cert(&next) != 0) {
		goto reschedule; /* engine unreachable: retry later */
	}

	for (int round = 0; round < ROUNDS_PER_RUN; round++) {
		if (batch_len == 0 && !build_batch()) {
			break;
		}
		int status = post_json(CONFIG_GATEWAY_ENGINE_PATH, batch, batch_len);

		last_status = status;
		if (status >= 200 && status < 300) {
			LOG_INF("Engine accepted batch %u (%d)%s", seq, status,
				catching_up ? ", catching up" : "");
			batch_len = 0;
			acknowledge();
			if (catching_up) {
				/* The XIAO sends its next window once acknowledged:
				 * collect it in a moment instead of a whole period
				 */
				next = K_MSEC(CONFIG_GATEWAY_VITALS_CATCHUP_MS);
			}
			retry_secs = RETRY_MIN_SECS;
			continue;
		}
		if (status == 400 || status == 413 || status == 422) {
			/* The engine will never take it (contract): drop it */
			LOG_ERR("Engine rejected batch %u (%d), dropped", seq, status);
			batch_len = 0;
			acknowledge(); /* resending can't help */
			continue;
		}
		/* 401/403 (certificate), 5xx, network or TLS: keep it, retry */
		LOG_WRN("Engine batch %u not sent (%d), retrying in %u s", seq, status, retry_secs);
		next = K_SECONDS(retry_secs);
		retry_secs = MIN(retry_secs * 2, RETRY_MAX_SECS);
		break;
	}

reschedule:
	uplink_schedule(&vitals_work, next);
}

/* ---- Setup ---- */

void vitals_init(void)
{
	int err = hw_id_get(gw_serial, sizeof(gw_serial));

	if (err || !vj_safe_token(gw_serial)) {
		LOG_ERR("No usable gateway serial (%d)", err);
		gw_serial[0] = '\0';
	} else {
		/* The engine requires this as the gateway certificate's CN */
		LOG_INF("Gateway serial (engine certificate CN): %s", gw_serial);
	}
	uplink_schedule(&vitals_work, K_SECONDS(CONFIG_GATEWAY_VITALS_PERIOD_SECS));
}

void vitals_send_now(void)
{
	retry_secs = RETRY_MIN_SECS;
	warned_unconfigured = false;
	uplink_schedule(&vitals_work, K_NO_WAIT);
}

const char *vitals_gateway_serial(void)
{
	return gw_serial;
}

int vitals_last_status(void)
{
	return last_status;
}
