/* See relay.h for the overall design. */

#include "relay.h"

#include <errno.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <memfault/metrics/metrics.h>

#include "mflt_identity.h"
#include "uplink.h"
#include "../xiao/xiao.h"

LOG_MODULE_REGISTER(relay, LOG_LEVEL_INF);

/* Largest chunk MDS sends: ATT MTU 247 - 3 (ATT header) - 1 (counter byte) */
#define CHUNK_MAX 243
#define MDS_SEQ_MASK 0x1f

struct relay_chunk {
	void *fifo_reserved; /* first word belongs to k_fifo */
	uint16_t len;
	uint8_t data[CHUNK_MAX];
};

K_MEM_SLAB_DEFINE_STATIC(chunk_slab, sizeof(struct relay_chunk), CONFIG_GATEWAY_RELAY_CHUNK_COUNT,
			 4);

void relay_queue_init(struct relay_queue *q)
{
	k_fifo_init(&q->chunks);
	atomic_set(&q->queued, 0);
	atomic_set(&q->paused, 0);
	q->seq_known = false;
}

void relay_connected(struct relay_queue *q)
{
	q->seq_known = false;
}

static void pause_stream(struct xiao *dev)
{
	if (atomic_cas(&dev->relay.paused, 0, 1)) {
		LOG_INF("%s: queue full, pausing stream", dev->id.serial);
		xiao_stream_changed(dev);
	}
}

void relay_push(struct xiao *dev, const uint8_t *data, uint16_t len)
{
	struct relay_queue *q = &dev->relay;
	struct relay_chunk *chunk;

	if (len < 2 || len - 1 > CHUNK_MAX) {
		LOG_WRN("%s: bad MDS notification (%u bytes)", dev->id.serial, len);
		return;
	}

	/* Byte 0 bits 0-4: chunk counter. A gap means chunks were lost on the
	 * XIAO side; Memfault discards the incomplete message.
	 */
	uint8_t seq = data[0] & MDS_SEQ_MASK;

	if (q->seq_known && seq != q->next_seq) {
		LOG_WRN("%s: chunk counter %u, expected %u", dev->id.serial, seq, q->next_seq);
		MEMFAULT_METRIC_ADD(relay_seq_gaps, 1);
	}
	q->next_seq = (seq + 1) & MDS_SEQ_MASK;
	q->seq_known = true;

	if (k_mem_slab_alloc(&chunk_slab, (void **)&chunk, K_NO_WAIT) != 0) {
		/* Only happens if pausing didn't stop the stream in time */
		LOG_ERR("%s: relay buffer full, chunk dropped", dev->id.serial);
		MEMFAULT_METRIC_ADD(relay_chunks_dropped, 1);
		pause_stream(dev);
		return;
	}

	chunk->len = len - 1;
	memcpy(chunk->data, &data[1], chunk->len);
	k_fifo_put(&q->chunks, chunk);

	atomic_val_t queued = atomic_inc(&q->queued) + 1;

	if (queued >= CONFIG_GATEWAY_RELAY_HIGH_WATER ||
	    k_mem_slab_num_free_get(&chunk_slab) < CONFIG_GATEWAY_RELAY_RESERVE) {
		pause_stream(dev);
	}

	uplink_kick();
}

bool relay_has_data(struct xiao *dev)
{
	return atomic_get(&dev->relay.queued) > 0;
}

struct upload_args {
	struct xiao *dev;
	sMemfaultHttpContext *ctx;
};

/* Runs inside mflt_as(dev), so each post goes to the XIAO's chunk URL. */
static int post_chunks(void *arg)
{
	struct upload_args *args = arg;
	struct relay_queue *q = &args->dev->relay;

	for (int i = 0; i < CONFIG_GATEWAY_RELAY_CHUNKS_PER_TURN; i++) {
		struct relay_chunk *chunk = k_fifo_peek_head(&q->chunks);

		if (chunk == NULL) {
			return 0;
		}

		int rv = memfault_zephyr_port_http_post_chunk(args->ctx, chunk->data, chunk->len);

		if (rv == -1 || rv == -2) {
			/* Connection problem: keep the chunk, retry later */
			return -EIO;
		}

		if (rv == 0) {
			MEMFAULT_METRIC_ADD(relay_chunks_posted, 1);
		} else {
			/* Memfault answered with an error status. Retrying the
			 * same chunk would block this XIAO's queue forever.
			 */
			LOG_ERR("%s: chunk rejected by Memfault", args->dev->id.serial);
			MEMFAULT_METRIC_ADD(relay_chunks_dropped, 1);
		}

		chunk = k_fifo_get(&q->chunks, K_NO_WAIT);
		k_mem_slab_free(&chunk_slab, chunk);
		atomic_dec(&q->queued);
	}

	return relay_has_data(args->dev) ? 1 : 0;
}

int relay_upload(struct xiao *dev, sMemfaultHttpContext *ctx)
{
	struct upload_args args = {.dev = dev, .ctx = ctx};
	int rv = mflt_as(&dev->id, post_chunks, &args);

	relay_update_flow(dev);
	return rv;
}

void relay_update_flow(struct xiao *dev)
{
	struct relay_queue *q = &dev->relay;

	if (atomic_get(&q->paused) && atomic_get(&q->queued) <= CONFIG_GATEWAY_RELAY_LOW_WATER &&
	    k_mem_slab_num_free_get(&chunk_slab) >= 2 * CONFIG_GATEWAY_RELAY_RESERVE) {
		atomic_set(&q->paused, 0);
		LOG_INF("%s: resuming stream", dev->id.serial);
		xiao_stream_changed(dev);
	}
}
