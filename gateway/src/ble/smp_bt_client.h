/*
 * MCUmgr SMP over GATT, client side: lets Zephyr's SMP client (img_mgmt,
 * os_mgmt and Memfault group clients, used by dfu_target_smp) talk to the
 * XIAO's SMP server.
 *
 * Zephyr's own Bluetooth SMP transport is server-only (it answers with
 * notifications), so this one goes the other way: requests are GATT writes
 * without response to the XIAO's SMP characteristic, split to fit the ATT
 * MTU (the XIAO reassembles them), and responses are notifications that are
 * reassembled here and handed to Zephyr's SMP stack.
 *
 * The transport talks to one XIAO at a time: the uplink thread binds the
 * XIAO it is checking or updating. Every link subscribes to SMP
 * notifications when it is set up; notifications from unbound links are
 * ignored.
 *
 * It registers as SMP_SERIAL_TRANSPORT because NCS's dfu_target_smp looks
 * the transport up by that type. The gateway has no real serial SMP.
 */
#pragma once

#include <stdint.h>
#include <zephyr/bluetooth/gatt.h>

struct link;
struct bt_gatt_dm;

struct smp_bt_handles {
	uint16_t value_handle;
	uint16_t ccc_handle;
	struct bt_gatt_subscribe_params sub;
	bool subscribed;
	void (*subscribe_done)(struct link *link, int err);
};

/* Register the transport with Zephyr's SMP client. */
int smp_bt_client_init(void);

/* Store handles from a completed discovery of the SMP service. */
int smp_bt_client_assign(struct link *link, struct bt_gatt_dm *dm);

/* Subscribe to the XIAO's SMP notifications (link setup). If this returns
 * 0, done(link, err) runs once the XIAO has answered (BT RX thread).
 * -ENOENT: the XIAO has no SMP service.
 */
int smp_bt_client_subscribe(struct link *link, void (*done)(struct link *link, int err));

/* The XIAO has an SMP service and the subscription to it succeeded. */
bool smp_bt_client_available(const struct link *link);

/* Uplink thread: send SMP requests to this link's XIAO. */
int smp_bt_client_bind(struct link *link);
void smp_bt_client_unbind(void);

/* Bluetooth: the link is going away. */
void smp_bt_client_link_lost(struct link *link);
