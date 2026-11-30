/*
 * Fetal heart rate: one reading per second into a buffer that survives
 * disconnections (CONFIG_WEARABLE_FHR_BUFFER_SECS), sent to the gateway over
 * the custom service in common/fhr_wire/fhr_wire.h. Readings are timestamped
 * here and, with secure pairing, signed with this XIAO's wearable key, and
 * freed only when the gateway says the integration engine has them.
 *
 * Readings come from the Doppler (src/doppler.h) or are simulated
 * (src/fhr_sim.h): "fhr source doppler|sim" in the debug shell switches and
 * saves the choice (kept across firmware updates); with none saved,
 * CONFIG_WEARABLE_FHR_START_* decides. Simulated batches carry
 * FHR_FLAG_SIMULATED. 0 = no heart rate detected (Doppler not connected, or
 * nothing on its display).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Call after bt_enable() (and secure_pairing_init(), which loads the key). */
void fhr_init(void);

/* A gateway is subscribed to the data (for the status LED). */
bool fhr_streaming(void);

/* For the shell */
struct fhr_stats {
	uint32_t produced;  /* readings taken since boot */
	uint32_t waiting;   /* kept until the engine has them */
	uint32_t in_flight; /* sent, acknowledgement not back yet */
	uint32_t dropped;   /* overwritten before they were acknowledged */
	bool have_time;
	bool signing;
};
void fhr_get_stats(struct fhr_stats *s);
