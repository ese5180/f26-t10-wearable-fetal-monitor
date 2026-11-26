/*
 * Wall-clock time from the gateway.
 *
 * The XIAO has no clock source of its own, so without this the Memfault SDK
 * can't timestamp events (reboots, traces, coredumps) and nRF Cloud uses the
 * time the data arrived instead, which can be hours late when the gateway
 * was offline.
 *
 * After pairing, this reads the gateway's Current Time Service, sets the
 * realtime clock (CONFIG_MEMFAULT_SYSTEM_TIME_SOURCE_SYS_CLOCK reads it) and
 * subscribes to updates the gateway sends after each SNTP sync. A peer
 * without the service (e.g. a phone) is skipped.
 */
#pragma once

#include <zephyr/bluetooth/conn.h>

/* Call once the connection is encrypted. */
void time_client_start(struct bt_conn *conn);
