/*
 * Telemetry relay: Memfault chunks from XIAOs, queued for the uplink thread.
 *
 *   BT RX thread                          uplink thread
 *   mds_client notification               uplink drain round
 *     relay_push(dev, chunk)  ── FIFO ──▶   relay_upload(dev, ctx)
 *
 * Chunks are opaque: the gateway never decodes them, it posts each one to
 * Memfault as the XIAO (see mflt_identity.h). Each XIAO has its own FIFO,
 * so its chunks stay in order; all XIAOs share one pool of chunk buffers.
 *
 * Flow control: MDS has no acknowledgements, so once the XIAO has notified a
 * chunk, it is gone from the XIAO. Instead of dropping chunks when the pool
 * fills, the relay pauses a XIAO's stream (MDS Data Export = 0) when its
 * queue is long or the pool is nearly empty, and resumes it once the uplink
 * has caught up. While paused, the data waits on the XIAO.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <memfault/ports/zephyr/http.h>

struct xiao;

struct relay_queue {
	struct k_fifo chunks;
	atomic_t queued;
	/* 1 while the XIAO has been asked to stop streaming */
	atomic_t paused;
	/* MDS 5-bit chunk counter; only touched on the BT RX thread */
	uint8_t next_seq;
	bool seq_known;
};

void relay_queue_init(struct relay_queue *q);

/* The XIAO (re)connected: MDS restarts its chunk counter at 0. */
void relay_connected(struct relay_queue *q);

/* BT RX thread: queue one MDS Data Export notification (counter byte + chunk). */
void relay_push(struct xiao *dev, const uint8_t *data, uint16_t len);

bool relay_has_data(struct xiao *dev);

/*
 * Uplink thread: post up to CONFIG_GATEWAY_RELAY_CHUNKS_PER_TURN of dev's
 * chunks on the open connection ctx, as dev.
 * Returns 1 if chunks remain, 0 if the queue is empty, or -EIO if the
 * connection failed (the failed chunk stays queued).
 */
int relay_upload(struct xiao *dev, sMemfaultHttpContext *ctx);

/* Uplink thread: resume a paused XIAO once there is room again. */
void relay_update_flow(struct xiao *dev);
