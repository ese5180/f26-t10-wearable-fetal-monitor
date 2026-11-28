/*
 * One Bluetooth connection to a XIAO, and the GATT clients that use it.
 *
 * A link lives exactly as long as the connection. What must outlive the
 * connection (identity, queued telemetry, OTA state) is in the XIAO's
 * registry record (xiao/xiao.h), which link->dev points to once the
 * XIAO's serial has been read.
 */
#pragma once

#include <zephyr/bluetooth/conn.h>

#include "fhr_client.h"
#include "mds_client.h"
#include "smp_bt_client.h"

struct xiao;

enum link_step {
	LINK_FREE,
	LINK_CONNECTING,
	LINK_SECURING,     /* pairing (MDS requires an encrypted link) */
	LINK_MTU,          /* ATT MTU exchange, for 243-byte chunks */
	LINK_WAIT_DISCOVERY,
	LINK_AUTH,         /* secure pairing: certificate handshake, then pairing */
	LINK_DISCOVERING,  /* MDS → identity → FHR → SMP */
	LINK_SUBSCRIBING,  /* FHR → SMP → MDS, one CCC write at a time */
	LINK_READY,
};

struct link {
	struct bt_conn *conn;
	enum link_step step;
	struct xiao *dev;

	struct bt_gatt_exchange_params mtu_params;
	struct mds_client mds;
	struct fhr_client fhr;
	struct smp_bt_handles smp;

#if defined(CONFIG_GATEWAY_SECURE_PAIRING)
	char cert_serial[40]; /* CN of the XIAO's wearable certificate */
#endif
};
