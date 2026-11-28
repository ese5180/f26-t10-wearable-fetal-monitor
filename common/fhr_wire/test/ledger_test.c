/*
 * Host test of fhr_ledger.c and the range acknowledgement messages:
 * live first, backlog newest first, the window and its live slot, per-batch
 * and cumulative acks, resend on a new subscription or after a silence,
 * overflow, and repeated or bogus acks.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fhr_ledger.h"

#define CAP 12

static uint8_t acked[FHR_LEDGER_BITMAP_BYTES(CAP)], sent[FHR_LEDGER_BITMAP_BYTES(CAP)];
static struct fhr_ledger l;

static uint32_t next(int64_t now)
{
	uint32_t k;

	if (!fhr_ledger_next(&l, now, &k)) {
		return UINT32_MAX;
	}
	fhr_ledger_sent(&l, k, now);
	return k;
}

static void ack(uint32_t k)
{
	fhr_ledger_ack(&l, k * FHR_BATCH_LEN, FHR_BATCH_LEN, 1000);
}

int main(void)
{
	fhr_ledger_init(&l, CAP, acked, sent);
	assert(next(0) == UINT32_MAX); /* nothing yet */

	/* Live in steady state: each batch goes as it completes, acked later */
	fhr_ledger_batch_done(&l);
	assert(next(0) == 0);
	assert(next(0) == UINT32_MAX);
	ack(0);
	assert(l.base == 1 && l.unacked == 0 && l.in_flight == 0);

	/* A gap: batches 1..8 complete while nobody listens */
	for (int i = 0; i < 8; i++) {
		fhr_ledger_batch_done(&l);
	}
	fhr_ledger_resend_all(&l, 0); /* gateway subscribes */
	/* Newest (live) first, then the backlog newest to oldest; the backlog
	 * stops while 3 wait, keeping the 4th slot for live data
	 */
	assert(next(0) == 8);
	assert(next(0) == 7);
	assert(next(0) == 6);
	assert(next(0) == UINT32_MAX);

	/* The next live batch goes at once, even mid-backlog */
	fhr_ledger_batch_done(&l); /* 9 */
	assert(next(0) == 9);
	assert(next(0) == UINT32_MAX); /* window full (4) */
	ack(7);
	assert(next(0) == UINT32_MAX); /* 3 waiting: still no backlog */

	/* Out of order acks: the buffer frees only from the old end */
	ack(8);
	assert(next(0) == 5);
	ack(5);
	ack(6);
	ack(9);
	assert(l.base == 1); /* 1..4 still unacknowledged */
	assert(next(0) == 4);
	assert(next(0) == 3);
	assert(next(0) == 2);
	assert(next(0) == UINT32_MAX);
	ack(4);
	ack(2);
	assert(next(0) == 1);
	assert(next(0) == UINT32_MAX); /* everything else acked or in flight */
	ack(1);
	assert(l.base == 3); /* 1 and 2 freed; 3 still waits */
	ack(3);
	assert(l.base == 10 && l.unacked == 0 && l.in_flight == 0);

	/* Repeated, early and bogus acks change nothing */
	ack(2);
	ack(500);
	fhr_ledger_ack(&l, 51, 3, 1000); /* not a whole batch */
	assert(l.base == 10 && l.head == 10 && l.unacked == 0);

	/* Cumulative ack (first protocol version) */
	for (int i = 0; i < 3; i++) {
		fhr_ledger_batch_done(&l);
	}
	fhr_ledger_ack_before(&l, 12 * FHR_BATCH_LEN, 1000);
	assert(l.base == 12 && l.unacked == 1);

	/* A batch unacknowledged for too long is sent again */
	assert(next(2000) == 12);
	assert(next(2000) == UINT32_MAX);
	assert(next(2000 + FHR_LEDGER_RESEND_MS - 1) == UINT32_MAX);
	assert(next(2000 + FHR_LEDGER_RESEND_MS) == 12);
	ack(12);

	/* The field bug: the gateway lost two backlog batches while live data
	 * kept being acknowledged. The lost ones are timed on their own, so
	 * the live acks don't keep them (and the window) stuck.
	 */
	fhr_ledger_init(&l, CAP, acked, sent);
	for (int i = 0; i < 6; i++) {
		fhr_ledger_batch_done(&l); /* 0..5 */
	}
	int64_t t = 0;

	assert(next(t) == 5 && next(t) == 4 && next(t) == 3); /* 4 and 3 get lost */
	ack(5);
	bool resent = false;

	for (uint32_t live = 6; live < 20 && !resent; live++) {
		t += 5000;
		fhr_ledger_batch_done(&l);
		/* As the XIAO does: send until the window is full; the live batch
		 * comes first, then anything due again
		 */
		assert(next(t) == live);
		ack(live);
		for (uint32_t k; (k = next(t)) != UINT32_MAX;) {
			if (k == 4 || k == 3) {
				resent = true; /* the lost ones, due again */
			} else {
				assert(k <= 2); /* the rest of the backlog: delivered */
				ack(k);
			}
		}
	}
	assert(resent && t == FHR_LEDGER_RESEND_MS); /* exactly when due, despite live acks */
	assert(l.in_flight >= 1);

	/* Overflow: the oldest unacknowledged batches are dropped and counted */
	fhr_ledger_init(&l, CAP, acked, sent);
	for (int i = 0; i < CAP + 3; i++) {
		fhr_ledger_batch_done(&l);
	}
	assert(l.base == 3 && l.unacked == CAP && l.dropped == 3 * FHR_BATCH_LEN);
	assert(next(0) == CAP + 2);
	/* A batch in flight that gets overwritten frees its window slot */
	fhr_ledger_resend_all(&l, 0);
	for (int i = 0; i < 3; i++) {
		(void)next(0); /* 14, 13, 12 */
	}
	for (int i = 0; i < CAP; i++) {
		fhr_ledger_batch_done(&l);
	}
	assert(l.in_flight == 0 && l.unacked == CAP);

	/* Range acknowledgement messages */
	struct fhr_range r[3] = {{1000, 5}, {412, 20}, {4294967290u, 5}};
	struct fhr_range p[FHR_ACK_RANGES_MAX];
	uint8_t msg[FHR_ACK_RANGES_LEN(FHR_ACK_RANGES_MAX)];
	size_t n, len = fhr_wire_ack_ranges(r, 3, msg);
	bool cumulative;

	assert(len == FHR_ACK_RANGES_LEN(3));
	assert(fhr_wire_parse_ctrl(msg, len, p, &n, &cumulative) && !cumulative && n == 3);
	assert(memcmp(p, r, 0) == 0 && p[1].seq == 412 && p[1].count == 20 && p[2].seq == 4294967290u);
	assert(!fhr_wire_parse_ctrl(msg, len - 1, p, &n, &cumulative));
	fhr_wire_ack(77, msg);
	assert(fhr_wire_parse_ctrl(msg, FHR_CTRL_ACK_LEN, p, &n, &cumulative) && cumulative &&
	       p[0].seq == 77);
	puts("fhr_ledger: all passed");
	return 0;
}
