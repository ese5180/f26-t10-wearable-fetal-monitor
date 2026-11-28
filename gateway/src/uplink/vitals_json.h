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

struct vj {
	char *buf;
	size_t cap;
	size_t len;
	bool overflow; /* something didn't fit: the batch must not be sent */
	int devices;   /* devices written so far */
};

void vj_init(struct vj *w, char *buf, size_t cap);

/* Characters the contract allows in serials and versions: [A-Za-z0-9_.+-], 1..32 */
bool vj_safe_token(const char *s);

void vj_batch_begin(struct vj *w, const char *gateway_serial, uint32_t boot, uint32_t seq,
		    const char *gateway_fw, int64_t sent_at_ms);

/*
 * One device with one series observation. v[i] == 0 is written as null.
 * fw may be NULL (left out).
 */
void vj_device_series(struct vj *w, const char *serial, const char *fw, const char *type,
		      int64_t t0_ms, uint32_t dt_ms, const uint8_t *v, size_t n);

/* Closes the batch. Returns the length, or 0 if anything overflowed. */
size_t vj_batch_end(struct vj *w);

/* Upper bound of the bytes vj_device_series() adds for n values. */
size_t vj_device_series_max(size_t n);
