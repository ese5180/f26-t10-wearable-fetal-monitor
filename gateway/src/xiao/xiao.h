/*
 * Registry of XIAO wearables known to this gateway.
 *
 * A record is keyed by the XIAO's Memfault serial, not its Bluetooth address:
 * the XIAO uses resolvable private addresses that change, and the gateway
 * doesn't store bonds. A record outlives the connection, so a XIAO that
 * disconnects keeps its queued telemetry (still uploaded, in order) and its
 * OTA state (it reboots during an update), and gets the same record back
 * when it reconnects.
 *
 * Threads:
 *  - Bluetooth RX thread: reports connects/disconnects, pushes chunks.
 *  - Uplink thread: uploads chunks, runs OTA.
 *  - System workqueue: applies MDS pause/resume (stream_work).
 * Fields marked "lock" may only change with xiao_lock() held. The uplink
 * thread pins a record (xiao_pin_next) while using it so it can't be reused.
 */
#pragma once

#include <stdbool.h>
#include <zephyr/kernel.h>

#include "../uplink/mflt_identity.h"
#include "../uplink/relay.h"
#include "../uplink/vitals.h"
#include "xiao_ota.h"

struct link;

#define XIAO_SLOTS (CONFIG_GATEWAY_MAX_XIAOS + 2)

struct xiao {
	/* Set when the record is created for a serial; constant afterwards */
	struct mflt_identity id;

	bool in_use;       /* lock */
	struct link *link; /* lock; NULL while disconnected */
	atomic_t pins;

	struct relay_queue relay;
	/* Fetal heart rate not yet sent to the integration engine */
	struct vitals_queue vitals;
	/* Pushes the desired MDS stream state (relay.paused, OTA) to the XIAO;
	 * delayable so a failed write can be retried
	 */
	struct k_work_delayable stream_work;

	struct xiao_ota ota;
};

void xiao_registry_init(void);

void xiao_lock(void);
void xiao_unlock(void);

/*
 * Bluetooth RX thread: a XIAO connected on link and its serial was read
 * from MDS. Returns its record with link attached: the existing one if it
 * is reconnecting, otherwise a newly created one. NULL if the registry is
 * full or this serial is already connected on another link.
 */
struct xiao *xiao_on_connect(struct link *link, const char *serial, const char *project_key);

/*
 * Bluetooth RX thread: the XIAO's link went away. The record stays (queued
 * chunks still upload, an update can resume); it is only reused once
 * nothing needs it (see alloc_record() in xiao.c).
 */
void xiao_on_disconnect(struct xiao *dev);

/*
 * Iterate over records: pins the next in-use record after index *pos and
 * returns it, or returns NULL at the end. A pinned record can't be reused
 * for another XIAO, so it can be used without holding xiao_lock(). Unpin
 * every record it returns:
 *
 *	int pos = -1;
 *	while ((dev = xiao_pin_next(&pos)) != NULL) {
 *		...
 *		xiao_unpin(dev);
 *	}
 */
struct xiao *xiao_pin_next(int *pos);
void xiao_unpin(struct xiao *dev);

size_t xiao_connected_count(void);

/* MDS stream should be on unless the relay paused it or an update is active. */
bool xiao_stream_wanted(struct xiao *dev);
void xiao_stream_changed(struct xiao *dev);
