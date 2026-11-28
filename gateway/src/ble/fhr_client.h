/*
 * Client of the XIAO's fetal heart rate service (common/fhr_wire/fhr_wire.h):
 * subscribes to its batches, hands each to the engine queue
 * (uplink/vitals.h), and acknowledges readings once the engine has them.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <zephyr/bluetooth/gatt.h>

#include "fhr_wire.h"

struct link;
struct xiao;
struct bt_gatt_dm;

struct fhr_client {
	struct bt_gatt_subscribe_params sub;
	uint16_t ctrl_handle;
	void (*subscribe_done)(struct link *link, int err);
};

/* From discovery of the service. -ENOENT: not there (old XIAO firmware). */
int fhr_client_assign(struct link *link, struct bt_gatt_dm *dm);

/*
 * Subscribe to the batches. The XIAO then (re)sends everything it hasn't had
 * acknowledged. If this returns 0, done(link, err) runs once the XIAO has
 * answered (BT RX thread).
 */
int fhr_client_subscribe(struct link *link, void (*done)(struct link *link, int err));

/*
 * Any thread: tell dev that the engine has these readings (each batch is
 * acknowledged on its own, as the XIAO sends live data first). Does nothing
 * if dev isn't connected (it resends them next time; the engine drops the
 * repeats).
 */
void fhr_client_ack(struct xiao *dev, const struct fhr_range *ranges, size_t n);
