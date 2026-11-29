# Experimental Doppler LCD capture
Enable with `-DEXTRA_CONF_FILE=overlay-doppler.conf` (append to existing extra fragments rather than replacing them). Default build remains simulated.

Proposed pins: XIAO D1/P0.03 = WR (Saleae D0), D2/P0.28 = DATA (Saleae D1). Verify board pinout and voltage first; use suitable level translation if above 3.3 V. Input-only, common ground for isolated bench testing only. Do not attach a USB-connected prototype to a person. CS is not used because the captured third channel did not provide reliable framing.

The parser uses a >=100 us gap and 15 consecutive 13-bit writes to addresses 9..23, with the inferred seven-segment map. Invalid digits, values above 255, or data older than one second return 0 (existing wire format's no-reading value). No physiological filtering. The mapping is not clinically validated.

GPIO ISR capture is experimental: the measured clock is near 294 kHz, and BLE interrupts may prevent reliable sampling. Verify against a logic analyzer; if needed use hardware capture or an external decoder. The pure C parser was host-compiled and replayed against digital(1).csv: 429 complete refreshes, 395 nonzero readings. Zephyr build and hardware tests have not been performed.
