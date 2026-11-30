/* See fhr_wire.h. */

#include "fhr_wire.h"

#include <string.h>

static void put_le(uint8_t *p, uint64_t v, int bytes)
{
	for (int i = 0; i < bytes; i++) {
		p[i] = (uint8_t)(v >> (8 * i));
	}
}

static uint64_t get_le(const uint8_t *p, int bytes)
{
	uint64_t v = 0;

	for (int i = bytes - 1; i >= 0; i--) {
		v = (v << 8) | p[i];
	}
	return v;
}

#define HDR 17 /* bytes before the readings */

size_t fhr_wire_body(const struct fhr_batch *b, uint8_t *out)
{
	out[0] = FHR_WIRE_VERSION;
	put_le(out + 1, b->seq, 4);
	put_le(out + 5, (uint64_t)b->t0_ms, 8);
	put_le(out + 13, b->dt_ms, 2);
	out[15] = b->n;
	out[16] = b->flags;
	memcpy(out + HDR, b->v, b->n);
	return HDR + (size_t)b->n;
}

size_t fhr_wire_encode(const struct fhr_batch *b, uint8_t *out)
{
	if (b->n == 0 || b->n > FHR_BATCH_LEN || b->sig_len > FHR_SIG_MAX) {
		return 0;
	}
	size_t len = fhr_wire_body(b, out);

	out[len++] = b->sig_len;
	memcpy(out + len, b->sig, b->sig_len);
	return len + b->sig_len;
}

bool fhr_wire_decode(const uint8_t *in, size_t len, struct fhr_batch *b)
{
	if (len < HDR + 1 || in[0] != FHR_WIRE_VERSION) {
		return false;
	}
	memset(b, 0, sizeof(*b));
	b->seq = (uint32_t)get_le(in + 1, 4);
	b->t0_ms = (int64_t)get_le(in + 5, 8);
	b->dt_ms = (uint16_t)get_le(in + 13, 2);
	b->n = in[15];
	b->flags = in[16];
	if (b->n == 0 || b->n > FHR_BATCH_LEN || len < HDR + 1 + (size_t)b->n) {
		return false;
	}
	memcpy(b->v, in + HDR, b->n);
	b->sig_len = in[HDR + b->n];
	if (b->sig_len > FHR_SIG_MAX || len != HDR + 1 + (size_t)b->n + b->sig_len) {
		return false;
	}
	memcpy(b->sig, in + HDR + 1 + b->n, b->sig_len);
	return true;
}

void fhr_wire_ack(uint32_t next_seq, uint8_t *out)
{
	out[0] = FHR_CTRL_ACK;
	put_le(out + 1, next_seq, 4);
}

bool fhr_wire_parse_ack(const uint8_t *in, size_t len, uint32_t *next_seq)
{
	if (len != FHR_CTRL_ACK_LEN || in[0] != FHR_CTRL_ACK) {
		return false;
	}
	*next_seq = (uint32_t)get_le(in + 1, 4);
	return true;
}

size_t fhr_wire_ack_ranges(const struct fhr_range *r, size_t n, uint8_t *out)
{
	if (n > FHR_ACK_RANGES_MAX) {
		n = FHR_ACK_RANGES_MAX;
	}
	out[0] = FHR_CTRL_ACK_RANGES;
	out[1] = (uint8_t)n;
	for (size_t i = 0; i < n; i++) {
		put_le(out + 2 + 5 * i, r[i].seq, 4);
		out[2 + 5 * i + 4] = r[i].count;
	}
	return FHR_ACK_RANGES_LEN(n);
}

bool fhr_wire_parse_ctrl(const uint8_t *in, size_t len, struct fhr_range *ranges, size_t *n,
			 bool *cumulative)
{
	uint32_t next;

	if (fhr_wire_parse_ack(in, len, &next)) {
		ranges[0].seq = next;
		ranges[0].count = 0;
		*n = 1;
		*cumulative = true;
		return true;
	}
	if (len < 2 || in[0] != FHR_CTRL_ACK_RANGES || in[1] > FHR_ACK_RANGES_MAX ||
	    len != FHR_ACK_RANGES_LEN(in[1])) {
		return false;
	}
	*n = in[1];
	*cumulative = false;
	for (size_t i = 0; i < *n; i++) {
		ranges[i].seq = (uint32_t)get_le(in + 2 + 5 * i, 4);
		ranges[i].count = in[2 + 5 * i + 4];
	}
	return true;
}
