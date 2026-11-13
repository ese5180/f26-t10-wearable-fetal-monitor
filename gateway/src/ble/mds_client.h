/*
 * Memfault Diagnostic Service (MDS) client.
 *
 * The XIAO's Memfault SDK packetizes coredumps, metrics, logs and events
 * into chunks and streams them over MDS. This client:
 *  1. reads the Device Identifier (the XIAO's Memfault serial) and
 *     Authorization ("Memfault-Project-Key:<key>"),
 *  2. subscribes to Data Export notifications and hands each one to the
 *     relay (uplink/relay.h),
 *  3. turns streaming on and off (Data Export = 1 / 0) for flow control.
 */
#pragma once

#include <stdbool.h>
#include <zephyr/bluetooth/gatt.h>

struct link;
struct bt_gatt_dm;

#define MDS_AUTH_MAX 96

struct mds_client {
	uint16_t device_id_handle;
	uint16_t auth_handle;
	uint16_t export_handle;
	uint16_t export_ccc_handle;

	/* Identity read (one characteristic at a time) */
	struct bt_gatt_read_params read;
	char serial[48];
	char auth[MDS_AUTH_MAX];
	size_t read_len;
	void (*identity_done)(struct link *link, int err);

	struct bt_gatt_subscribe_params export_sub;
	bool subscribed;
	void (*subscribe_done)(struct link *link, int err);

	/* Streaming on/off */
	struct bt_gatt_write_params write;
	uint8_t write_value;
	bool write_in_flight;
	int8_t stream_on; /* last value written: -1 unknown, 0 off, 1 on */
};

/* Store handles from a completed discovery of the MDS service. */
int mds_client_assign(struct link *link, struct bt_gatt_dm *dm);

/* Read serial and project key; done(link, err) runs on the BT RX thread. */
int mds_client_read_identity(struct link *link, void (*done)(struct link *link, int err));

/* Project key without the "Memfault-Project-Key:" prefix. */
const char *mds_client_project_key(const struct link *link);

/* Subscribe to Data Export. link->dev must be set. If this returns 0,
 * done(link, err) runs once the XIAO has answered (BT RX thread); on
 * success, streaming starts.
 */
int mds_client_subscribe(struct link *link, void (*done)(struct link *link, int err));

/* struct xiao's stream_work handler: make the XIAO's streaming match
 * xiao_stream_wanted(). Retries until it succeeds or the XIAO disconnects.
 */
void mds_client_stream_work(struct k_work *work);
