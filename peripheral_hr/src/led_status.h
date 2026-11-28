/*
 * Connection status on the XIAO's blue LED (SRS 03):
 *
 *   blinking  advertising / connecting to a gateway
 *   solid     a gateway is receiving fetal heart rate (fhr.h)
 *   off       the last attempt failed (handshake or pairing refused); blinks
 *             again after CONFIG_WEARABLE_LED_FAILED_SECS
 *
 * The green LED next to USB is the charger's, not ours.
 */
#pragma once

void led_status_init(void);

/* A connection attempt failed (secure pairing refused). */
void led_status_failed(void);
