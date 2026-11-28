/*
 * Heart Rate Service client: subscribes to Heart Rate Measurement
 * notifications. The XIAO sends the fetal heart rate this way; each reading
 * goes to the integration engine queue (uplink/vitals.h).
 */
#pragma once

#include <zephyr/bluetooth/gatt.h>

struct link;
struct bt_gatt_dm;

struct hrs_client {
	struct bt_gatt_subscribe_params sub;
	void (*subscribe_done)(struct link *link, int err);
};

int hrs_client_assign(struct link *link, struct bt_gatt_dm *dm);

/* Subscribe to Heart Rate Measurement. If this returns 0, done(link, err)
 * runs once the XIAO has answered (BT RX thread). -ENOENT: no such service.
 */
int hrs_client_subscribe(struct link *link, void (*done)(struct link *link, int err));
