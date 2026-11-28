/*
 * Certificate-authenticated pairing with XIAOs (CONFIG_GATEWAY_SECURE_PAIRING,
 * overlay-secure-pairing.conf). Off by default.
 *
 * Before pairing, the gateway and the XIAO run the certificate handshake in
 * common/sonic_auth (the XIAO must hold a wearable-CA certificate, the
 * gateway shows its gateway-CA one), which hands each side the other's
 * Bluetooth out-of-band (OOB) pairing data. The gateway then pairs in LE
 * Secure Connections OOB mode: security level 4, authenticated, so an
 * attacker in the middle can't complete it. Any genuine gateway can do this
 * with any genuine XIAO (roaming); nothing is stored between connections.
 *
 * Sequence in central.c: connect -> MTU -> (one link at a time, the discovery
 * queue) handshake -> pairing at level 4 -> discovery; the XIAO's Memfault
 * serial must equal the serial in its certificate.
 *
 * The handshake runs on the system work queue (certificate parsing needs
 * more stack than the Bluetooth thread has; the PSA crypto itself runs in
 * TF-M) and never calls back into central.c: on success it
 * requests level 4 security, on failure it disconnects, and central.c
 * carries on from security_changed / disconnected on the Bluetooth thread.
 *
 * Transport: one characteristic on the XIAO. The gateway writes a message in
 * fragments and reads the reply in fragments; each fragment starts with a
 * flags byte (bit 0: more fragments follow, bit 1: reply not ready yet).
 */
#pragma once

#include <stddef.h>
#include <zephyr/bluetooth/conn.h>

#if defined(CONFIG_GATEWAY_SECURE_PAIRING)

/* Same as peripheral_hr/src/secure_pairing.h */
#define BT_UUID_SONIC_PAIRING_VAL \
	BT_UUID_128_ENCODE(0x3b8a6f10, 0x7c1e, 0x4d2b, 0x9f47, 0x5a0c2e8d1b01)
#define BT_UUID_SONIC_AUTH_VAL \
	BT_UUID_128_ENCODE(0x3b8a6f10, 0x7c1e, 0x4d2b, 0x9f47, 0x5a0c2e8d1b03)

/* Call after bt_enable(). */
void secure_pairing_init(void);

/* Bluetooth thread: start the handshake on conn (one at a time). */
int secure_pairing_start(struct bt_conn *conn);

/*
 * Bluetooth thread, after pairing succeeded: the serial in the XIAO's
 * certificate (the CN). False if conn isn't the link just authenticated.
 */
bool secure_pairing_peer_serial(struct bt_conn *conn, char *buf, size_t size);

/* Bluetooth thread: conn went away; abandon its handshake. */
void secure_pairing_lost(struct bt_conn *conn);

#endif
