/*
 * Host test of fhr_wire.c: round trip, malformed input, and the signed body
 * of a fixed batch against the same bytes the engine builds
 * (integration_engine/tests/test_signatures.py, BODY_HEX).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fhr_wire.h"

#define BODY_HEX "01e8030000009f9f3a9e010000e8030596970000ff"

int main(void)
{
	struct fhr_batch b = {
		.seq = 1000,
		.t0_ms = 1779100000000LL,
		.dt_ms = 1000,
		.n = 5,
		.v = {150, 151, 0, 0, 255},
		.sig_len = 3,
		.sig = {0xAA, 0xBB, 0xCC},
	};
	uint8_t body[FHR_BODY_MAX], msg[FHR_MSG_MAX];
	char hex[2 * FHR_BODY_MAX + 1];
	struct fhr_batch d;
	size_t n = fhr_wire_body(&b, body);

	for (size_t i = 0; i < n; i++) {
		sprintf(hex + 2 * i, "%02x", body[i]);
	}
	printf("body %s\n", hex);
	assert(strcmp(hex, BODY_HEX) == 0);

	size_t len = fhr_wire_encode(&b, msg);

	assert(len == n + 1 + 3);
	assert(fhr_wire_decode(msg, len, &d));
	assert(d.seq == b.seq && d.t0_ms == b.t0_ms && d.dt_ms == b.dt_ms && d.n == 5);
	assert(memcmp(d.v, b.v, 5) == 0 && d.sig_len == 3 && memcmp(d.sig, b.sig, 3) == 0);
	assert(!fhr_wire_decode(msg, len - 1, &d));  /* truncated */
	assert(!fhr_wire_decode(msg, len + 1, &d));  /* trailing byte */
	msg[0] = 2;
	assert(!fhr_wire_decode(msg, len, &d));      /* unknown version */
	b.n = 6;
	assert(fhr_wire_encode(&b, msg) == 0);       /* too many readings */

	uint8_t ack[FHR_CTRL_ACK_LEN];
	uint32_t next;

	fhr_wire_ack(123456, ack);
	assert(fhr_wire_parse_ack(ack, sizeof(ack), &next) && next == 123456);
	assert(!fhr_wire_parse_ack(ack, 4, &next));
	puts("fhr_wire: all passed");
	return 0;
}
