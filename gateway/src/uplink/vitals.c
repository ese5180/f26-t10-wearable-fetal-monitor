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

#include "engine_creds.h"
#include "uplink.h"
#include "vitals_json.h"
#include "../xiao/xiao.h"

LOG_MODULE_REGISTER(vitals, LOG_LEVEL_INF);

#define DT_MS            (CONFIG_GATEWAY_VITALS_DT_SECS * 1000)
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

/* ---- Queues (lock held) ---- */

static void drop_front(struct vitals_queue *q, int64_t n)
{
	if (n >= q->count) {
		q->first_slot += n;
		q->count = 0;
		return;
	}
	memmove(q->v, q->v + n, q->count - n);
	q->count -= n;
	q->first_slot += n;
}

void vitals_queue_init(struct vitals_queue *q)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	q->first_slot = 0;
	q->count = 0;
	k_spin_unlock(&lock, key);
}

void vitals_record_fhr(struct xiao *dev, uint16_t bpm)
{
	int64_t t;

	if (dev == NULL || bpm == 0 || !now_ms(&t)) {
		return; /* no time yet: drop rather than send a wrong one */
	}
	if (bpm > UINT8_MAX) {
		bpm = UINT8_MAX; /* the engine drops values outside 50-240 */
	}

	int64_t slot = t / DT_MS;
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct vitals_queue *q = &dev->vitals;

	if (q->count == 0) {
		q->first_slot = slot;
	}
	int64_t idx = slot - q->first_slot;

	if (idx >= 0) {
		if (idx >= CONFIG_GATEWAY_VITALS_SLOTS) {
			/* Full: the oldest values go */
			drop_front(q, idx - CONFIG_GATEWAY_VITALS_SLOTS + 1);
			if (q->count == 0) {
				q->first_slot = slot;
			}
			idx = slot - q->first_slot;
		}
		if (idx >= q->count) {
			memset(&q->v[q->count], 0, idx - q->count);
			q->count = idx + 1;
		}
		q->v[idx] = (uint8_t)bpm; /* latest in the slot wins */
	}
	/* idx < 0: the clock stepped back; ignore until it catches up */
	k_spin_unlock(&lock, key);
}

bool vitals_pending(struct xiao *dev)
{
	return dev->vitals.count > 0;
}

/*
 * Move up to max ended slots out of dev's queue into out, without leading
 * or trailing empty slots. Returns how many were copied (0: nothing to send)
 * and their first slot in *first.
 */
static size_t take(struct xiao *dev, int64_t now_slot, uint8_t *out, size_t max, int64_t *first)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct vitals_queue *q = &dev->vitals;
	int64_t ended = MIN((int64_t)q->count, now_slot - q->first_slot);
	size_t lead = 0;
	size_t n;

	if (ended <= 0) {
		k_spin_unlock(&lock, key);
		return 0;
	}
	while (lead < (size_t)ended && q->v[lead] == 0) {
		lead++;
	}
	n = MIN((size_t)ended - lead, max);
	*first = q->first_slot + lead;
	memcpy(out, &q->v[lead], n);
	drop_front(q, lead + n);
	k_spin_unlock(&lock, key);

	while (n > 0 && out[n - 1] == 0) {
		n--;
	}
	return n;
}

/* ---- Batches (uplink thread) ---- */

/* Builds the next batch into batch[]. False: nothing to send. */
static bool build_batch(void)
{
	static uint8_t values[CONFIG_GATEWAY_VITALS_SLOTS];
	struct vj w;
	struct xiao *dev;
	int64_t now;
	int pos = -1;

	if (!now_ms(&now)) {
		return false;
	}
	int64_t now_slot = now / DT_MS;

	vj_init(&w, batch, sizeof(batch));
	vj_batch_begin(&w, gw_serial, engine_boot_count(), seq + 1, APP_VERSION_STRING, now);

	while ((dev = xiao_pin_next(&pos)) != NULL) {
		size_t room = sizeof(batch) - w.len;
		size_t fixed = vj_device_series_max(0) + 8; /* + closing "]}" */
		int64_t first;
		size_t n;

		if (!vj_safe_token(dev->id.serial)) {
			LOG_WRN("XIAO serial not usable in a batch, skipped");
			xiao_unpin(dev);
			continue;
		}
		if (room <= fixed + 5) {
			xiao_unpin(dev); /* full: the rest goes in the next batch */
			break;
		}
		n = take(dev, now_slot, values, MIN((room - fixed) / 5, sizeof(values)), &first);
		if (n > 0) {
			const char *fw = dev->id.ota_info_valid && vj_safe_token(dev->id.sw_version)
						 ? dev->id.sw_version
						 : NULL;

			vj_device_series(&w, dev->id.serial, fw, OBS_TYPE, first * DT_MS, DT_MS,
					 values, n);
		}
		xiao_unpin(dev);
	}

	if (w.devices == 0) {
		return false;
	}
	batch_len = vj_batch_end(&w);
	if (batch_len == 0) {
		/* Can't happen with vj_device_series_max(); never send a cut batch */
		LOG_ERR("Batch overflowed, %d devices' values lost", w.devices);
		return false;
	}
	seq++;
	return true;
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
		/* Still empty the queues, so the backlog doesn't hold XIAO records */
		if (batch_len == 0) {
			(void)build_batch();
			batch_len = 0;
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
			LOG_INF("Engine accepted batch %u (%d)", seq, status);
			batch_len = 0;
			retry_secs = RETRY_MIN_SECS;
			continue;
		}
		if (status == 400 || status == 413 || status == 422) {
			/* The engine will never take it (contract): drop it */
			LOG_ERR("Engine rejected batch %u (%d), dropped", seq, status);
			batch_len = 0;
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
