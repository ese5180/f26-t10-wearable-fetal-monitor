/*
 * The XIAO's record of which heart rate batches the engine has, and which to
 * send next (see fhr_wire.h). Plain C, tested on the host (test/).
 *
 * Batch k holds readings k*FHR_BATCH_LEN .. +FHR_BATCH_LEN-1. Batches from
 * `base` (the oldest kept) to `head` (exclusive: the next to complete) are
 * in the buffer. Each has two bits: acked (the engine has it) and sent
 * (sent on this subscription, acknowledgement not back yet). The buffer
 * frees batches from the old end once they are acknowledged.
 *
 * What goes next (fhr_ledger_next):
 *   1. the newest batch, if it hasn't been sent: live data first;
 *   2. otherwise the newest unacknowledged, unsent batch before it: the
 *      backlog, newest to oldest, so the recent past fills in first.
 * At most FHR_WINDOW / FHR_BATCH_LEN batches wait for acknowledgement at a
 * time, and the backlog may only use all but one of them, so a live batch
 * never waits behind it. A batch not acknowledged within
 * FHR_LEDGER_RESEND_MS of being sent counts as lost (the gateway may have
 * dropped it, e.g. while the engine was unreachable) and is sent again.
 * This is timed per batch: acknowledgements of other batches (live data)
 * don't keep a lost one waiting.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "fhr_wire.h"

#define FHR_LEDGER_RESEND_MS 30000
#define FHR_LEDGER_WINDOW    (FHR_WINDOW / FHR_BATCH_LEN)
#define FHR_LEDGER_BITMAP_BYTES(batches) (((batches) + 7) / 8)

struct fhr_ledger {
	uint32_t cap;       /* batches the buffer holds */
	uint8_t *acked;     /* FHR_LEDGER_BITMAP_BYTES(cap) each */
	uint8_t *sent;
	uint32_t base;      /* oldest batch kept */
	uint32_t head;      /* batches completed */
	uint32_t in_flight; /* sent, not acknowledged (entries in flight[]) */
	uint32_t unacked;   /* kept, not acknowledged */
	uint32_t dropped;   /* readings overwritten before acknowledgement */
	struct {
		uint32_t batch;
		int64_t sent_ms;
	} flight[FHR_LEDGER_WINDOW];
};

/* acked and sent: zeroed arrays of FHR_LEDGER_BITMAP_BYTES(cap) bytes */
void fhr_ledger_init(struct fhr_ledger *l, uint32_t cap, uint8_t *acked, uint8_t *sent);

/* Batch `head` is complete. If the buffer is full, the oldest batch goes. */
void fhr_ledger_batch_done(struct fhr_ledger *l);

/* The batch to send now, if any. Call fhr_ledger_sent() once it is sent. */
bool fhr_ledger_next(struct fhr_ledger *l, int64_t now_ms, uint32_t *batch);

void fhr_ledger_sent(struct fhr_ledger *l, uint32_t batch, int64_t now_ms);

/* The engine has readings seq .. seq+count-1 (whole batches only). */
void fhr_ledger_ack(struct fhr_ledger *l, uint32_t seq, uint32_t count, int64_t now_ms);

/* The engine has every reading before next_seq. */
void fhr_ledger_ack_before(struct fhr_ledger *l, uint32_t next_seq, int64_t now_ms);

/* New subscription: everything unacknowledged is to be sent again. */
void fhr_ledger_resend_all(struct fhr_ledger *l, int64_t now_ms);
