/*
 * The uplink thread: the one thread that talks to nRF Cloud (Memfault).
 *
 * Every Memfault HTTPS request runs here: the gateway's own telemetry, the
 * XIAOs' relayed chunks, release checks (gateway and XIAO) and SNTP. Running
 * them on one thread means:
 *  - the gateway and XIAO identities can't mix (see mflt_identity.h),
 *  - at most one TLS connection is open from here at a time (the other TLS
 *    context, CONFIG_NET_SOCKETS_TLS_MAX_CONTEXTS=2, is for a download),
 *  - nothing blocks the system workqueue for the length of an HTTPS request.
 *
 * Work it runs:
 *  - drain: one round of uploads. The gateway's own data first, then up to
 *    CONFIG_GATEWAY_RELAY_CHUNKS_PER_TURN chunks per XIAO, all on one TLS
 *    connection. It re-queues itself while data remains, so ticks and OTA
 *    steps can run between rounds.
 *  - tick (every CONFIG_GATEWAY_TICK_INTERVAL_SECS): sync the clock, upload,
 *    check for a gateway release, schedule XIAO release checks.
 *  - OTA steps (xiao/xiao_ota.c).
 * This replaces the Memfault SDK's periodic upload thread
 * (CONFIG_MEMFAULT_HTTP_PERIODIC_UPLOAD=n).
 */
#pragma once

#include <stdbool.h>
#include <zephyr/kernel.h>

/* Start the thread. Call before Bluetooth and Wi-Fi start. */
void uplink_init(void);

k_tid_t uplink_thread(void);

/* Wi-Fi: Internet reachable or not (NET_EVENT_L4_CONNECTED/DISCONNECTED). */
void uplink_set_online(bool online);
bool uplink_online(void);

/* Any thread: there is data to upload. */
void uplink_kick(void);

/* Run work on the uplink thread. */
void uplink_submit(struct k_work *work);
void uplink_schedule(struct k_work_delayable *work, k_timeout_t delay);

/* A gateway firmware download is in progress (XIAO updates must wait). */
bool uplink_gateway_fota_active(void);
