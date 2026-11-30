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

static struct fhr_batch batch(uint32_t seq, uint8_t sig_len)
{
	struct fhr_batch b = {
		.seq = seq,
		.t0_ms = 1795705800000LL + (int64_t)seq * 1000,
		.dt_ms = 1000,
		.n = 5,
		.v = {140, 141, 0, 143, 255},
		.sig_len = sig_len,
	};

	for (int i = 0; i < sig_len; i++) {
		b.sig[i] = (uint8_t)(i * 37 + 1);
	}
	return b;
}

int main(void)
{
	struct vj w;
	struct fhr_batch b;

	/* 1: one XIAO, two signed batches (the second simulated), a 0 (no heart rate
	 * detected), fw known
	 */
	vj_init(&w, buf, sizeof(buf));
	vj_batch_begin(&w, "F4CE36A0B1C2", 3, 1, "0.2.0", 1795705860000LL);
	vj_device_begin(&w, "7BA7BD6C04540382", "0.1.1");
	b = batch(0, 71);
	vj_fhr_batch(&w, "fetal_heart_rate", &b);
	b = batch(5, 72);
	b.flags = FHR_FLAG_SIMULATED;
	vj_fhr_batch(&w, "fetal_heart_rate", &b);
	vj_device_end(&w);
	emit("one_device", vj_batch_end(&w));

	/* 2: two XIAOs, one without fw, one unsigned (no "sig"); no gateway time */
	vj_init(&w, buf, sizeof(buf));
	vj_batch_begin(&w, "F4CE36A0B1C2", 3, 2, "0.2.0", 0);
	vj_device_begin(&w, "7BA7BD6C04540382", "0.1.1");
	b = batch(10, 70);
	vj_fhr_batch(&w, "fetal_heart_rate", &b);
	vj_device_end(&w);
	vj_device_begin(&w, "0123456789ABCDEF", NULL);
	b = batch(4294967290u, 0);
	b.t0_ms = 1795705800000LL;
	vj_fhr_batch(&w, "fetal_heart_rate", &b);
	vj_device_end(&w);
	emit("two_devices", vj_batch_end(&w));

	/* 3: as much as vitals.c would take with the size bounds fits the 2 KB buffer */
	vj_init(&w, buf, sizeof(buf));
	vj_batch_begin(&w, "F4CE36A0B1C2", 4294967295u, 4294967295u, "0.2.0+1", 1795705860000LL);
	for (int d = 0; d < 6; d++) {
		char serial[17];
		size_t room = sizeof(buf) - w.len;

		if (room <= vj_device_max(1) + 8) {
			break;
		}
		size_t fits = (room - 8 - vj_device_max(0)) / vj_fhr_batch_max();

		snprintf(serial, sizeof(serial), "51%014d", d);
		vj_device_begin(&w, serial, "0.1.1-abcdefghijklmnopqrstuvwxyz");
		for (size_t i = 0; i < fits && i < 4; i++) {
			b = batch(4294967290u, 72);
			b.t0_ms = 4102444799000LL - 5000;
			vj_fhr_batch(&w, "fetal_heart_rate", &b);
		}
		vj_device_end(&w);
	}
	emit("worst_case_sized_to_fit", vj_batch_end(&w));

	/* 4: overflow is reported, never a cut batch */
	char small[64];
	vj_init(&w, small, sizeof(small));
	vj_batch_begin(&w, "F4CE36A0B1C2", 1, 1, "0.2.0", 0);
	vj_device_begin(&w, "7BA7BD6C04540382", NULL);
	b = batch(0, 72);
	vj_fhr_batch(&w, "fetal_heart_rate", &b);
	vj_device_end(&w);
	fprintf(stderr, "overflow_detected\n");
	printf("%s\n", vj_batch_end(&w) == 0 && w.overflow ? "OVERFLOW" : "NO-OVERFLOW");

	/* 5: a wearable certificate for POST /v1/wearables (DER bytes 0..499) */
	static uint8_t der[500];

	for (size_t i = 0; i < sizeof(der); i++) {
		der[i] = (uint8_t)i;
	}
	emit("wearable_cert", vj_wearable_cert(buf, sizeof(buf), "7BA7BD6C04540382", der, sizeof(der)));
	fprintf(stderr, "wearable_cert_overflow\n");
	printf("%s\n", vj_wearable_cert(small, sizeof(small), "7BA7BD6C04540382", der, sizeof(der)) == 0
				? "OVERFLOW" : "NO-OVERFLOW");

	/* 6: token rules */
	fprintf(stderr, "safe_tokens\n");
	printf("%d%d%d%d%d\n", vj_safe_token("F4CE36A0B1C2"), vj_safe_token("0.3.1+abc"),
	       vj_safe_token("bad\"quote"), vj_safe_token(""),
	       vj_safe_token("123456789012345678901234567890123"));
	return 0;
}
