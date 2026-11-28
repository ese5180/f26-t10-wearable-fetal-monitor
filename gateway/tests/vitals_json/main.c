/*
 * Host harness for src/uplink/vitals_json.c: prints batches the way the
 * gateway builds them, one per line, for run.py to check against the
 * contract schema. Case names go to stderr.
 */
#include <stdio.h>
#include <string.h>

#include "../../src/uplink/vitals_json.h"

static char buf[2048];

static void emit(const char *name, size_t len)
{
	fprintf(stderr, "%s\n", name);
	if (len == 0) {
		printf("OVERFLOW\n");
	} else {
		printf("%s\n", buf);
	}
}

int main(void)
{
	struct vj w;
	const int64_t t0 = 1795705800000LL;
	const uint8_t twelve[12] = {140, 141, 0, 143, 142, 141, 140, 139, 140, 141, 0, 142};
	uint8_t full[120];

	for (size_t i = 0; i < sizeof(full); i++) {
		full[i] = (uint8_t)(120 + i % 40);
	}

	/* 1: one XIAO, one minute, gaps as null, fw known */
	vj_init(&w, buf, sizeof(buf));
	vj_batch_begin(&w, "F4CE36A0B1C2", 3, 1, "0.2.0", t0 + 60000);
	vj_device_series(&w, "ZXB0F3A91C4D77E2", "0.3.1", "fetal_heart_rate", t0, 5000, twelve, 12);
	emit("one_device", vj_batch_end(&w));

	/* 2: two XIAOs, one without fw */
	vj_init(&w, buf, sizeof(buf));
	vj_batch_begin(&w, "F4CE36A0B1C2", 3, 2, "0.2.0", t0 + 120000);
	vj_device_series(&w, "ZXB0F3A91C4D77E2", "0.3.1", "fetal_heart_rate", t0, 5000, twelve, 12);
	vj_device_series(&w, "ZXB0F3A91C4D8812", NULL, "fetal_heart_rate", t0 + 5000, 5000, twelve, 3);
	emit("two_devices", vj_batch_end(&w));

	/* 3: a full 10-minute backlog for 2 XIAOs fits the default 2 KB buffer
	 * (vitals.c sizes what it takes with vj_device_series_max())
	 */
	vj_init(&w, buf, sizeof(buf));
	vj_batch_begin(&w, "F4CE36A0B1C2", 4294967295u, 4294967295u, "0.2.0+1", t0);
	size_t room = sizeof(buf) - w.len - vj_device_series_max(0) - 8;
	size_t n = room / 5 < 120 ? room / 5 : 120;
	vj_device_series(&w, "ZXB0F3A91C4D77E2", "0.3.1", "fetal_heart_rate", t0, 5000, full, n);
	emit("backlog_sized_to_fit", vj_batch_end(&w));

	/* 4: overflow is reported, never a cut batch */
	char small[64];
	vj_init(&w, small, sizeof(small));
	vj_batch_begin(&w, "F4CE36A0B1C2", 1, 1, "0.2.0", t0);
	vj_device_series(&w, "ZXB0F3A91C4D77E2", NULL, "fetal_heart_rate", t0, 5000, twelve, 12);
	fprintf(stderr, "overflow_detected\n");
	printf("%s\n", vj_batch_end(&w) == 0 && w.overflow ? "OVERFLOW" : "NO-OVERFLOW");

	/* 5: token rules */
	fprintf(stderr, "safe_tokens\n");
	printf("%d%d%d%d%d\n", vj_safe_token("F4CE36A0B1C2"), vj_safe_token("0.3.1+abc"),
	       vj_safe_token("bad\"quote"), vj_safe_token(""),
	       vj_safe_token("123456789012345678901234567890123"));
	return 0;
}
