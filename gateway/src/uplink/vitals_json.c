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

void vj_device_series(struct vj *w, const char *serial, const char *fw, const char *type,
		      int64_t t0_ms, uint32_t dt_ms, const uint8_t *v, size_t n)
{
	puts_(w, w->devices > 0 ? ",{\"serial\":" : "{\"serial\":");
	put_str(w, serial);
	if (fw != NULL) {
		puts_(w, ",\"fw\":");
		put_str(w, fw);
	}
	puts_(w, ",\"observations\":[{\"type\":");
	put_str(w, type);
	puts_(w, ",\"t0\":");
	put_i64(w, t0_ms);
	puts_(w, ",\"dt_ms\":");
	put_i64(w, dt_ms);
	puts_(w, ",\"v\":[");
	for (size_t i = 0; i < n; i++) {
		if (i > 0) {
			puts_(w, ",");
		}
		if (v[i] == 0) {
			puts_(w, "null");
		} else {
			put_i64(w, v[i]);
		}
	}
	puts_(w, "]}]}");
	w->devices++;
}

size_t vj_batch_end(struct vj *w)
{
	puts_(w, "]}");
	return w->overflow ? 0 : w->len;
}

size_t vj_device_series_max(size_t n)
{
	/* fixed text + two 32-char tokens + type + two 20-digit numbers, then
	 * "null," per value
	 */
	return 160 + 2 * 34 + 32 + 2 * 20 + n * 5;
}
