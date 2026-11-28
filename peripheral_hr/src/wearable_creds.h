/*
 * The XIAO's credentials for secure pairing (CONFIG_WEARABLE_SECURE_PAIRING):
 *
 *   gca   the gateway CA: a gateway must prove it holds a certificate from it
 *   cert  this XIAO's certificate from the wearable CA (CN = its serial)
 *   key   this XIAO's private key
 *
 * Kept in NCS trusted storage (the PSA Protected Storage API, encrypted
 * with ChaCha20-Poly1305 into the settings partition), across reboots and
 * firmware updates. Provisioned once over the debug shell ("auth cred", or
 * gateway/tools/provision_engine.py --device xiao).
 *
 * The storage key is derived from the chip's hardware unique key (HUK) in
 * the CryptoCell. The nRF52840 keeps the HUK in a flash page; MCUboot loads
 * it into the CryptoCell and locks the page at every boot
 * (mcuboot_huk/load_huk.c), so the app can use it but not read it. The app
 * creates the key on its first run (wearable_creds_boot()). Erasing the
 * HUK page, or the whole chip, makes the stored credentials unreadable:
 * provision again.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

enum wearable_cred {
	WEARABLE_CRED_GATEWAY_CA,
	WEARABLE_CRED_CERT,
	WEARABLE_CRED_KEY,
	WEARABLE_CRED_COUNT,
};

/*
 * Before bt_enable(): check that MCUboot loaded the HUK; on the first run,
 * create it and restart. Without it, credentials are unavailable.
 */
void wearable_creds_boot(void);

/* Load stored credentials into RAM. */
void wearable_creds_init(void);

/* All three are loaded. */
bool wearable_creds_ready(void);

/* A loaded credential as NUL-terminated PEM; *len includes the NUL. NULL if absent. */
const char *wearable_creds_pem(enum wearable_cred which, size_t *len);

const char *wearable_cred_name(enum wearable_cred which);

/* Store a PEM credential (replacing any). */
int wearable_creds_store(enum wearable_cred which, const char *pem, size_t len);

/* Remove all three. */
int wearable_creds_delete(void);
