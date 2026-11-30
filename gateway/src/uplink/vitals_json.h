/*
 * Writes a measurement batch as contract JSON (contract/README.md,
 * contract/ingest-batch.schema.json) into a fixed buffer.
 *
 * Plain C with no Zephyr dependencies, so the same code is compiled on the
 * host and its output checked against the contract schema
 * (gateway/tests/vitals_json/).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fhr_wire.h"

struct vj {
	char *buf;
	size_t cap;
	size_t len;
	bool overflow; /* something didn't fit: the batch must not be sent */
	int devices;   /* devices written so far */
	int obs;       /* observations of the current device */
};

void vj_init(struct vj *w, char *buf, size_t cap);

/* Characters the contract allows in serials and versions: [A-Za-z0-9_.+-], 1..32 */
bool vj_safe_token(const char *s);

void vj_batch_begin(struct vj *w, const char *gateway_serial, uint32_t boot, uint32_t seq,
		    const char *gateway_fw, int64_t sent_at_ms);

/* One device: begin, then one observation per XIAO batch, then end. fw may be NULL. */
void vj_device_begin(struct vj *w, const char *serial, const char *fw);

/*
 * One XIAO batch as a series observation with its seq and signature
 * (contract/README.md). v[i] == 0 (no heart rate detected) is written as 0;
 * "simulated" is FHR_FLAG_SIMULATED.
 */
void vj_fhr_batch(struct vj *w, const char *type, const struct fhr_batch *b);

void vj_device_end(struct vj *w);

/*
 * The body of POST /v1/wearables: {"serial": ..., "cert": base64 DER}.
 * Returns the length, or 0 if it didn't fit.
 */
size_t vj_wearable_cert(char *buf, size_t cap, const char *serial, const uint8_t *der, size_t len);

/* Closes the batch. Returns the length, or 0 if anything overflowed. */
size_t vj_batch_end(struct vj *w);

/* Upper bounds of the bytes a device with this many batches, and one batch, add. */
size_t vj_device_max(size_t batches);
size_t vj_fhr_batch_max(void);
