/*
 * A made-up but plausible fetal heart rate, one reading per call (1 s):
 * a baseline of 130-150 bpm picked at boot, slow drift, beat-to-beat
 * variability of a few bpm, and an acceleration (+15-25 bpm for 15-40 s)
 * every few minutes. Never 0: no dropouts. Same model as the engine's
 * gateway simulator (integration_engine/src/sonic_engine/gateway_sim.py).
 */
#pragma once

#include <stdint.h>

uint8_t fhr_sim_next(void);
