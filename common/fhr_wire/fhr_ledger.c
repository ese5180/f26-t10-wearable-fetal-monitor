/* See fhr_ledger.h. */

#include "fhr_ledger.h"

#include <string.h>

#define WINDOW_BATCHES FHR_LEDGER_WINDOW

static bool get(const uint8_t *bits, const struct fhr_ledger *l, uint32_t k)
{
	uint32_t i = k % l->cap;

	return bits[i / 8] & (1u << (i % 8));
}

static void put(uint8_t *bits, const struct fhr_ledger *l, uint32_t k, bool v)
{
	uint32_t i = k % l->cap;

	if (v) {
		bits[i / 8] |= (uint8_t)(1u << (i % 8));
	} else {
		bits[i / 8] &= (uint8_t)~(1u << (i % 8));
	}
}

void fhr_ledger_init(struct fhr_ledger *l, uint32_t cap, uint8_t *acked, uint8_t *sent)
{
	memset(l, 0, sizeof(*l));
	l->cap = cap;
	l->acked = acked;
	l->sent = sent;
	memset(acked, 0, FHR_LEDGER_BITMAP_BYTES(cap));
	memset(sent, 0, FHR_LEDGER_BITMAP_BYTES(cap));
}

/* Batch k is no longer waiting for an acknowledgement */
static void land(struct fhr_ledger *l, uint32_t k)
{
	if (!get(l->sent, l, k)) {
		return;
	}
	put(l->sent, l, k, false);
	for (uint32_t i = 0; i < l->in_flight; i++) {
		if (l->flight[i].batch == k) {
			l->flight[i] = l->flight[--l->in_flight];
			return;
		}
	}
}

/* Forget batch `base` (acknowledged, or overwritten) */
static void pop(struct fhr_ledger *l)
{
	if (!get(l->acked, l, l->base)) {
		l->unacked--;
		l->dropped += FHR_BATCH_LEN;
		land(l, l->base);
	}
	put(l->acked, l, l->base, false);
	put(l->sent, l, l->base, false);
	l->base++;
}

void fhr_ledger_batch_done(struct fhr_ledger *l)
{
	if (l->head - l->base == l->cap) {
		pop(l); /* full: the oldest goes, acknowledged or not */
	}
	put(l->acked, l, l->head, false);
	put(l->sent, l, l->head, false);
	l->head++;
	l->unacked++;
}

bool fhr_ledger_next(struct fhr_ledger *l, int64_t now_ms, uint32_t *batch)
{
	/* A batch that went unacknowledged too long was lost: send it again */
	for (uint32_t i = 0; i < l->in_flight;) {
		if (now_ms - l->flight[i].sent_ms >= FHR_LEDGER_RESEND_MS) {
			land(l, l->flight[i].batch); /* moves the last entry to i */
		} else {
			i++;
		}
	}
	if (l->head == l->base || l->in_flight >= WINDOW_BATCHES) {
		return false;
	}
	/* Live: the newest complete batch */
	uint32_t k = l->head - 1;

	if (!get(l->acked, l, k) && !get(l->sent, l, k)) {
		*batch = k;
		return true;
	}
	/* Backlog, newest first, leaving one slot for the next live batch */
	if (l->in_flight >= WINDOW_BATCHES - 1) {
		return false;
	}
	while (k != l->base) {
		k--;
		if (!get(l->acked, l, k) && !get(l->sent, l, k)) {
			*batch = k;
			return true;
		}
	}
	return false;
}

void fhr_ledger_sent(struct fhr_ledger *l, uint32_t k, int64_t now_ms)
{
	if (k - l->base < l->head - l->base && !get(l->acked, l, k) && !get(l->sent, l, k) &&
	    l->in_flight < WINDOW_BATCHES) {
		put(l->sent, l, k, true);
		l->flight[l->in_flight].batch = k;
		l->flight[l->in_flight].sent_ms = now_ms;
		l->in_flight++;
	}
}

void fhr_ledger_ack(struct fhr_ledger *l, uint32_t seq, uint32_t count, int64_t now_ms)
{
	/* Whole batches inside the range */
	uint32_t first = (seq + FHR_BATCH_LEN - 1) / FHR_BATCH_LEN;
	uint64_t end = ((uint64_t)seq + count) / FHR_BATCH_LEN;

	for (uint64_t k64 = first; k64 < end; k64++) {
		uint32_t k = (uint32_t)k64;

		if (k - l->base >= l->head - l->base || get(l->acked, l, k)) {
			continue; /* not kept (already freed, dropped, or not yet taken) */
		}
		put(l->acked, l, k, true);
		l->unacked--;
		land(l, k);
	}
	(void)now_ms;
	while (l->base != l->head && get(l->acked, l, l->base)) {
		pop(l);
	}
}

void fhr_ledger_ack_before(struct fhr_ledger *l, uint32_t next_seq, int64_t now_ms)
{
	uint32_t from = l->base * FHR_BATCH_LEN;

	if ((int32_t)(next_seq - from) > 0) {
		fhr_ledger_ack(l, from, next_seq - from, now_ms);
	}
}

void fhr_ledger_resend_all(struct fhr_ledger *l, int64_t now_ms)
{
	while (l->in_flight > 0) {
		land(l, l->flight[0].batch);
	}
	(void)now_ms;
}
