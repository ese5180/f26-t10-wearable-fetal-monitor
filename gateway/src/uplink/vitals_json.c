/* See vitals_json.h. */

#include "vitals_json.h"

#include <string.h>

void vj_init(struct vj *w, char *buf, size_t cap)
{
	w->buf = buf;
	w->cap = cap;
	w->len = 0;
	w->overflow = cap == 0;
	w->devices = 0;
	if (cap > 0) {
		buf[0] = '\0';
	}
}

static void put(struct vj *w, const char *s, size_t n)
{
	if (w->overflow || w->len + n + 1 > w->cap) {
		w->overflow = true;
		return;
	}
	memcpy(w->buf + w->len, s, n);
	w->len += n;
	w->buf[w->len] = '\0';
}

static void puts_(struct vj *w, const char *s)
{
	put(w, s, strlen(s));
}

/* Decimal without printf: 64-bit printf support varies between C libraries */
static void put_i64(struct vj *w, int64_t value)
{
	char tmp[21];
	size_t i = sizeof(tmp);
	uint64_t u = value < 0 ? (uint64_t)0 - (uint64_t)value : (uint64_t)value;

	do {
		tmp[--i] = (char)('0' + u % 10);
		u /= 10;
	} while (u != 0 && i > 1);
	if (value < 0) {
		tmp[--i] = '-';
	}
	put(w, &tmp[i], sizeof(tmp) - i);
}

bool vj_safe_token(const char *s)
{
	size_t n = 0;

	if (s == NULL) {
		return false;
	}
	for (; s[n] != '\0'; n++) {
		char c = s[n];
		bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
			  c == '_' || c == '.' || c == '+' || c == '-';

		if (!ok || n >= 32) {
			return false;
		}
	}
	return n > 0;
}

/* Callers pass only vj_safe_token() strings, so no JSON escaping is needed */
static void put_str(struct vj *w, const char *s)
{
	puts_(w, "\"");
	puts_(w, s);
	puts_(w, "\"");
}

void vj_batch_begin(struct vj *w, const char *gateway_serial, uint32_t boot, uint32_t seq,
		    const char *gateway_fw, int64_t sent_at_ms)
{
	puts_(w, "{\"schema\":1,\"batch_id\":\"");
	puts_(w, gateway_serial);
	puts_(w, "-");
	put_i64(w, boot);
	puts_(w, "-");
	put_i64(w, seq);
	puts_(w, "\",\"gateway\":{\"serial\":");
	put_str(w, gateway_serial);
	puts_(w, ",\"fw\":");
	put_str(w, gateway_fw);
	puts_(w, "},\"sent_at\":");
	put_i64(w, sent_at_ms);
	puts_(w, ",\"devices\":[");
}

static void put_base64(struct vj *w, const uint8_t *data, size_t n)
{
	static const char abc[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char out[4];

	for (size_t i = 0; i < n; i += 3) {
		uint32_t v = (uint32_t)data[i] << 16;
		size_t left = n - i;

		if (left > 1) {
			v |= (uint32_t)data[i + 1] << 8;
		}
		if (left > 2) {
			v |= data[i + 2];
		}
		out[0] = abc[(v >> 18) & 63];
		out[1] = abc[(v >> 12) & 63];
		out[2] = left > 1 ? abc[(v >> 6) & 63] : '=';
		out[3] = left > 2 ? abc[v & 63] : '=';
		put(w, out, 4);
	}
}

void vj_device_begin(struct vj *w, const char *serial, const char *fw)
{
	puts_(w, w->devices > 0 ? ",{\"serial\":" : "{\"serial\":");
	put_str(w, serial);
	if (fw != NULL) {
		puts_(w, ",\"fw\":");
		put_str(w, fw);
	}
	puts_(w, ",\"observations\":[");
	w->obs = 0;
}

void vj_fhr_batch(struct vj *w, const char *type, const struct fhr_batch *b)
{
	puts_(w, w->obs > 0 ? ",{\"type\":" : "{\"type\":");
	put_str(w, type);
	puts_(w, ",\"seq\":");
	put_i64(w, b->seq);
	puts_(w, ",\"t0\":");
	put_i64(w, b->t0_ms);
	puts_(w, ",\"dt_ms\":");
	put_i64(w, b->dt_ms);
	puts_(w, ",\"v\":[");
	for (size_t i = 0; i < b->n; i++) {
		if (i > 0) {
			puts_(w, ",");
		}
		put_i64(w, b->v[i]); /* 0 = no heart rate detected, sent as 0 */
	}
	puts_(w, "]");
	/* Signed by the XIAO, so the engine needs it to check the signature */
	puts_(w, (b->flags & FHR_FLAG_SIMULATED) ? ",\"simulated\":true"
						  : ",\"simulated\":false");
	if (b->sig_len > 0) {
		puts_(w, ",\"sig\":\"");
		put_base64(w, b->sig, b->sig_len);
		puts_(w, "\"");
	}
	puts_(w, "}");
	w->obs++;
}

void vj_device_end(struct vj *w)
{
	puts_(w, "]}");
	w->devices++;
}

size_t vj_wearable_cert(char *buf, size_t cap, const char *serial, const uint8_t *der, size_t len)
{
	struct vj w;

	vj_init(&w, buf, cap);
	puts_(&w, "{\"serial\":");
	put_str(&w, serial);
	puts_(&w, ",\"cert\":\"");
	put_base64(&w, der, len);
	puts_(&w, "\"}");
	return w.overflow ? 0 : w.len;
}

size_t vj_batch_end(struct vj *w)
{
	puts_(w, "]}");
	return w->overflow ? 0 : w->len;
}

size_t vj_device_max(size_t batches)
{
	/* serial, fw (32-char tokens, quoted), fixed text, closing "]}" */
	return 40 + 2 * 34 + batches * vj_fhr_batch_max();
}

size_t vj_fhr_batch_max(void)
{
	/* fixed text + type + seq, t0, dt (20 digits each) + "255," per value
	 * + ',"simulated":false' + base64 signature
	 */
	return 60 + 34 + 3 * 20 + FHR_BATCH_LEN * 4 + 19 + 4 * ((FHR_SIG_MAX + 2) / 3);
}
