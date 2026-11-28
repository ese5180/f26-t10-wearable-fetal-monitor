/*
 * Certificate-authenticated pairing with gateways (CONFIG_WEARABLE_SECURE_PAIRING,
 * overlay-secure-pairing.conf). Responder side of
 * gateway/src/ble/secure_pairing.h; protocol in common/sonic_auth.
 *
 * A gateway first proves it holds a gateway-CA certificate and this XIAO
 * proves its wearable-CA one; only then does the XIAO hand over its
 * Bluetooth OOB pairing data, and pairing happens in LE Secure Connections
 * OOB mode (security level 4). MDS (Memfault data), fetal heart rate and the
 * gateway's clock are used only on such a level 4 link. Any genuine gateway
 * works (roaming); nothing is stored per gateway.
 *
 * Phones can still pair the old way (Just Works, level 2) for MCUmgr
 * updates, but get no MDS or heart rate data.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <zephyr/bluetooth/conn.h>

/* Same as gateway/src/ble/secure_pairing.h */
#define BT_UUID_SONIC_PAIRING_VAL \
	BT_UUID_128_ENCODE(0x3b8a6f10, 0x7c1e, 0x4d2b, 0x9f47, 0x5a0c2e8d1b01)
#define BT_UUID_SONIC_AUTH_VAL \
	BT_UUID_128_ENCODE(0x3b8a6f10, 0x7c1e, 0x4d2b, 0x9f47, 0x5a0c2e8d1b03)

/* Call after bt_enable() and settings_load(). */
void secure_pairing_init(void);

/* bt_conn_auth_cb.oob_data_request */
void secure_pairing_oob_request(struct bt_conn *conn, struct bt_conn_oob_info *info);

/* conn finished the handshake and is paired at level 4 */
bool secure_pairing_trusted(struct bt_conn *conn);

/* For the shell: what the handshake is doing, and the last gateway's serial */
const char *secure_pairing_state(void);
const char *secure_pairing_last_gateway(void);
