/*
 * Wall-clock time for the gateway and the XIAOs.
 */
#pragma once

int time_sync_init(void);

/* CS: time_sync_now is called on the uplink thread to enqueue a GATT notification to all BLE connections on the server */
void time_sync_now(void);
