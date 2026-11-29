/* See fhr_sim.h. Integer maths in hundredths of a bpm. */

#include "fhr_sim.h"

#include <zephyr/random/random.h>
#include <zephyr/sys/util.h>

#define ACCEL_ONE_IN 180 /* seconds, on average, between accelerations */

/* Uniform in [lo, hi] */
static int32_t uniform(int32_t lo, int32_t hi)
{
	return lo + (int32_t)(sys_rand32_get() % (uint32_t)(hi - lo + 1));
}

uint8_t fhr_sim_next(void)
{
	static int32_t baseline; /* 0 until the first call */
	static int32_t drift;    /* slow wander, about +-4 bpm */
	static int32_t noise;    /* beat-to-beat variability */
	static int32_t accel_len, accel_left, accel_peak;
	int32_t accel = 0;

	if (baseline == 0) {
		baseline = uniform(13000, 15000);
	}

	/* Random walk pulled back towards 0 */
	drift += uniform(-20, 20) - drift / 100;

	/* AR(1): standard deviation about 2.4 bpm, so a band of roughly 10 bpm
	 * (moderate variability)
	 */
	noise = noise * 7 / 10 + uniform(-300, 300);

	if (accel_left == 0 && uniform(1, ACCEL_ONE_IN) == 1) {
		accel_len = uniform(15, 40);
		accel_left = accel_len;
		accel_peak = uniform(1500, 2500);
	}
	if (accel_left > 0) {
		/* Rises over the first third, holds, falls over the last third */
		int32_t ramp = MAX(accel_len / 3, 1);
		int32_t t = MIN(accel_len - accel_left + 1, accel_left);

		accel = accel_peak * MIN(t, ramp) / ramp;
		accel_left--;
	}

	return (uint8_t)CLAMP((baseline + drift + noise + accel + 50) / 100, 1, 255);
}
