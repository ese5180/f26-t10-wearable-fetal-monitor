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

	for (int i = 0; i < q->count; i++) {
		if (q->b[i].seq == b->seq) {
			goto out; /* already have it (a resend) */
		}
	}
	if (q->count < VITALS_QUEUE_LEN) {
		q->b[q->count++] = *b;
	} else {
		full = true; /* the XIAO's window should prevent this */
	}
out:
	k_spin_unlock(&lock, key);
	if (full) {
		LOG_WRN("%s: queue full, readings %u.. dropped (the XIAO resends them)",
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

/* What a POST acknowledges once the engine accepts it */
static struct {
	char serial[MFLT_ID_STR_MAX];
	uint8_t count;
	struct fhr_range ranges[VITALS_QUEUE_LEN]; /* one per batch taken */
} inflight[XIAO_SLOTS];
static int inflight_count;
/* The batch being sent holds old readings: a XIAO is working through a backlog */
static bool catching_up;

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
	inflight_count = 0;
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
			strncpy(inflight[inflight_count].serial, dev->id.serial,
				sizeof(inflight[0].serial) - 1);
			for (size_t i = 0; i < n; i++) {
				inflight[inflight_count].ranges[i].seq = taken[i].seq;
				inflight[inflight_count].ranges[i].count = taken[i].n;
			}
			inflight[inflight_count].count = n;
			inflight_count++;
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
		inflight_count = 0;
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
	inflight_count = 0;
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

/* POST batch[] to the engine. Returns the HTTP status, or -errno. */
static int post_batch(void)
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
		 CONFIG_GATEWAY_ENGINE_PATH, CONFIG_GATEWAY_ENGINE_HOST, (unsigned)batch_len);
	rv = send_all(fd, head, strlen(head));
	if (rv == 0) {
		rv = send_all(fd, batch, batch_len);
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
			inflight_count = 0;
		}
		goto reschedule;
	}
	if (!uplink_online()) {
		goto reschedule;
	}

	for (int round = 0; round < ROUNDS_PER_RUN; round++) {
		if (batch_len == 0 && !build_batch()) {
			break;
		}
		int status = post_batch();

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
