/*
 * Fetal heart rate from a handheld Doppler's LCD bus: D1 = the LCD driver's
 * write strobe, D2 = its data line, read with SPIS2 + EasyDMA. D3 drives D0
 * (the SPIS chip select) through an external jumper. TIMER4 counts write
 * strobes to find the end of each burst. See doppler.c.
 *
 * The capture runs on its own thread, so nothing else waits for it: with no
 * Doppler connected, readings are simply 0.
 */
#pragma once

#include <stdint.h>

struct doppler_sample {
	uint8_t bpm;         /* decoded in the last second; 0 = none on the display */
	uint32_t edges;      /* write strobes since init (wraps) */
	uint32_t transfers;  /* SPIS bursts captured */
	uint32_t bytes;      /* bytes captured, all bursts */
	uint32_t last_bits;  /* strobes in the last burst */
	uint32_t last_bytes; /* bytes in the last burst */
	uint32_t frames;     /* complete display refreshes decoded */
	uint32_t errors;     /* capture errors (the capture stops at the first) */
};

/* 0, or a negative errno if this board has no Doppler pins or setup failed */
int doppler_init(void);

/* Latest reading and counters. -ENODEV if doppler_init() didn't succeed. */
int doppler_measure(struct doppler_sample *s);
