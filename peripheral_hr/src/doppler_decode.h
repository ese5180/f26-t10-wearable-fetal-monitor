#pragma once
#include <stdint.h>
#include <stdbool.h>
struct doppler_decoder { uint16_t word; uint8_t bits, next, ram[15]; };
/* gap means >= 100 us since previous rising edge; returns true on full refresh. */
bool doppler_feed(struct doppler_decoder *d, bool gap, unsigned bit, uint8_t *bpm);
