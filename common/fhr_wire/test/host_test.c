/*
 * Host test of fhr_wire.c: round trip, malformed input, and the signed body
 * of a fixed batch against the same bytes the engine builds
 * (integration_engine/tests/test_signatures.py, BODY_HEX).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fhr_wire.h"

/* Simulated flag set */
#define BODY_HEX "02e8030000009f9f3a9e010000e803050196970000ff"

static void check_body(const struct fhr_batch *b, const char *want)
{
	uint8_t body[FHR_BODY_MAX];
	char hex[2 * FHR_BODY_MAX + 1];
	size_t n = fhr_wire_body(b, body);

	for (size_t i = 0; i < n; i++) {
		sprintf(hex + 2 * i, "%02x", body[i]);
	}
	printf("body %s\n", hex);
	assert(strcmp(hex, want) == 0);
}

static void round_trip(const struct fhr_batch *b)
{
	uint8_t msg[FHR_MSG_MAX];
	struct fhr_batch d;
	size_t len = fhr_wire_encode(b, msg);

	assert(len > 0);
	assert(fhr_wire_decode(msg, len, &d));
	assert(d.flags == b->flags);
	assert(d.seq == b->seq && d.t0_ms == b->t0_ms && d.dt_ms == b->dt_ms && d.n == b->n);
	assert(memcmp(d.v, b->v, b->n) == 0 && d.sig_len == b->sig_len &&
	       memcmp(d.sig, b->sig, b->sig_len) == 0);
	assert(!fhr_wire_decode(msg, len - 1, &d)); /* truncated */
	assert(!fhr_wire_decode(msg, len + 1, &d)); /* trailing byte */
	msg[0] = 1;
	assert(!fhr_wire_decode(msg, len, &d));     /* version 1 (no flags): refused */
}

int main(void)
{
	struct fhr_batch b = {
		.flags = FHR_FLAG_SIMULATED,
		.seq = 1000,
		.t0_ms = 1779100000000LL,
		.dt_ms = 1000,
		.n = 5,
		.v = {150, 151, 0, 0, 255},
		.sig_len = 3,
		.sig = {0xAA, 0xBB, 0xCC},
	};

	check_body(&b, BODY_HEX);
	round_trip(&b);
	b.flags = 0;
	b.sig_len = FHR_SIG_MAX;
	round_trip(&b);

	uint8_t msg[FHR_MSG_MAX];

	b.n = 6;
	assert(fhr_wire_encode(&b, msg) == 0); /* too many readings */

	uint8_t ack[FHR_CTRL_ACK_LEN];
	uint32_t next;

	fhr_wire_ack(123456, ack);
	assert(fhr_wire_parse_ack(ack, sizeof(ack), &next) && next == 123456);
	assert(!fhr_wire_parse_ack(ack, 4, &next));
	puts("fhr_wire: all passed");
	return 0;
}
