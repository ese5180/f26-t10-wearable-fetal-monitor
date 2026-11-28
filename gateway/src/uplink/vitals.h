/*
 * Fetal heart rate to the integration engine.
 *
 *   BT RX thread                            uplink thread, every 10 s
 *   fhr_client notification                 vitals batch round
 *     vitals_record_batch(dev, batch) ─ q ─▶ build one contract batch for all
 *                                             XIAOs, POST it to the engine
 *                                             (HTTPS, mutual TLS), then
 *                                             acknowledge to each XIAO
 *
 * The XIAO timestamps, numbers and signs its readings and keeps them until
 * acknowledged (common/fhr_wire/fhr_wire.h); the gateway only passes batches
 * on unchanged. It acknowledges a XIAO's readings only after the engine
 * accepted the POST that carried them, so a gateway that loses power or
 * its connection loses nothing: the XIAO sends them again, through this
 * gateway or another, and the engine drops the repeats.
 *
 * A POST is built once and kept unchanged (same batch_id) until the engine
 * accepts it (2xx) or rejects it for good (400/413/422, also acknowledged:
 * it never will be valid); other failures are retried after 30 s, doubling
 * to 10 min. The XIAO sends its newest batch first and the backlog newest
 * to oldest, with at most FHR_WINDOW readings waiting for acknowledgement,
 * so each record's queue never needs more than that. Each batch is
 * acknowledged on its own (ranges).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "fhr_wire.h"

struct xiao;

#define VITALS_QUEUE_LEN (FHR_WINDOW / FHR_BATCH_LEN)

struct vitals_queue {
	uint8_t count;
	struct fhr_batch b[VITALS_QUEUE_LEN];
};

void vitals_queue_init(struct vitals_queue *q);

/* BT RX thread: a batch from dev. */
void vitals_record_batch(struct xiao *dev, const struct fhr_batch *b);

/* BT RX thread: dev is (re)subscribing and will resend; drop what's queued. */
void vitals_clear(struct xiao *dev);

/* dev has batches not yet sent (its record must not be reused). */
bool vitals_pending(struct xiao *dev);

/* Start the periodic batch round on the uplink thread. Call after uplink_init(). */
void vitals_init(void);

/* Run a batch round now (debug shell). */
void vitals_send_now(void);

/* For the debug shell */
const char *vitals_gateway_serial(void);
int vitals_last_status(void); /* last HTTP status from the engine, or -errno, 0 if none */
