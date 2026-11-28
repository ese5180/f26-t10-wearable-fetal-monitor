/*
 * The gateway's credentials for the integration engine (mutual TLS):
 *
 *   ca    the server CA: the engine's certificate must be signed by it
 *   cert  this gateway's certificate (CN = the gateway's serial)
 *   key   this gateway's private key
 *
 * They live in TF-M Protected Storage (secure partition, encrypted with a
 * key derived from the chip's hardware unique key, kept across reboots and
 * firmware updates; SEC 03). They are never compiled into the firmware.
 * Provisioned once over the debug shell ("engine cred", see engine_shell.c,
 * or gateway/tools/provision_engine.py). A full chip erase removes them.
 *
 * At boot they are loaded into the TLS credential store under
 * CONFIG_GATEWAY_ENGINE_SEC_TAG, where the TLS socket finds them. Protected
 * Storage also keeps the boot counter used in batch ids.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum engine_cred {
	ENGINE_CRED_CA,
	ENGINE_CRED_CERT,
	ENGINE_CRED_KEY,
	ENGINE_CRED_COUNT,
};

/* Load stored credentials into the TLS store; bump the boot counter. */
void engine_creds_init(void);

/* All three credentials are loaded. */
bool engine_creds_ready(void);

/* Stored size in bytes, 0 if absent. */
size_t engine_creds_size(enum engine_cred which);

const char *engine_cred_name(enum engine_cred which);

/* Store a PEM credential (replacing any) and reload the TLS store. */
int engine_creds_store(enum engine_cred which, const char *pem, size_t len);

/* Remove all three from Protected Storage and the TLS store. */
int engine_creds_delete(void);

/* This boot's number (1 on the first boot); part of every batch_id. */
uint32_t engine_boot_count(void);
