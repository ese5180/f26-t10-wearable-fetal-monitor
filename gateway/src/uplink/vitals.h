/*
 * Fetal heart rate to the integration engine.
 *
 *   BT RX thread                           uplink thread, every 10 s
 *   hrs_client notification                vitals batch round
 *     vitals_record_fhr(dev, bpm) ─ slots ─▶ build one contract batch for all
 *                                             XIAOs, POST it to the engine
 *                                             (HTTPS, mutual TLS)
 *
 * Each XIAO's record holds a queue of 1 s slots (CONFIG_GATEWAY_VITALS_DT_MS)
 * with the latest value in each; an empty slot is sent as null. The engine
 * makes both the live trace and the per-minute summaries from these. Times are
 * the gateway's clock (SNTP) when the notification arrived; nothing is
 * recorded before the clock is set. Only slots that have ended are sent.
 *
 * A batch is built once and kept unchanged (same batch_id) until the engine
 * accepts it (2xx) or rejects it for good (400/413/422); other failures are
 * retried after 30 s, doubling to 10 min. While the engine is unreachable,
 * each XIAO keeps the last CONFIG_GATEWAY_VITALS_SLOTS slots.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct xiao;

struct vitals_queue {
	int64_t first_slot; /* slot number (Unix ms / slot length) of v[0] */
	uint16_t count;     /* slots in use */
	uint8_t v[CONFIG_GATEWAY_VITALS_SLOTS]; /* bpm; 0 = no value */
};

void vitals_queue_init(struct vitals_queue *q);

/* BT RX thread: a Heart Rate Measurement (fetal bpm) from dev. */
void vitals_record_fhr(struct xiao *dev, uint16_t bpm);

/* dev has values not yet sent (its record must not be reused). */
bool vitals_pending(struct xiao *dev);

/* Start the periodic batch round on the uplink thread. Call after uplink_init(). */
void vitals_init(void);

/* Run a batch round now (debug shell). */
void vitals_send_now(void);

/* For the debug shell */
const char *vitals_gateway_serial(void);
int vitals_last_status(void); /* last HTTP status from the engine, or -errno, 0 if none */
