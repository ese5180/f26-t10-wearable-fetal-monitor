/* See engine_creds.h. */

#include "engine_creds.h"

#include <errno.h>
#include <string.h>
#include <psa/protected_storage.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/tls_credentials.h>

LOG_MODULE_REGISTER(engine_creds, LOG_LEVEL_INF);

/* Protected Storage ids: "SONIC" + index */
#define UID_BASE       0x534F4E4943000000ULL
#define UID_BOOT_COUNT (UID_BASE + 0x10)

/* TLS_CREDENTIAL_NONE: kept in RAM only, not given to the TLS store */
static const enum tls_credential_type tls_type[ENGINE_CRED_COUNT] = {
	[ENGINE_CRED_CA] = TLS_CREDENTIAL_CA_CERTIFICATE,
	[ENGINE_CRED_CERT] = TLS_CREDENTIAL_PUBLIC_CERTIFICATE,
	[ENGINE_CRED_KEY] = TLS_CREDENTIAL_PRIVATE_KEY,
	[ENGINE_CRED_WEARABLE_CA] = TLS_CREDENTIAL_NONE,
};

static const char *const names[ENGINE_CRED_COUNT] = {"ca", "cert", "key", "wca"};

/* The TLS store keeps pointers into these, so they live forever. +1: PEM
 * credentials are passed to the TLS stack with their terminating NUL.
 */
static char buf[ENGINE_CRED_COUNT][CONFIG_GATEWAY_ENGINE_CRED_MAX + 1];
static size_t len[ENGINE_CRED_COUNT];
static bool loaded[ENGINE_CRED_COUNT];
static uint32_t boot_count;
static K_MUTEX_DEFINE(lock);

const char *engine_cred_name(enum engine_cred which)
{
	return which < ENGINE_CRED_COUNT ? names[which] : "?";
}

static void unload(enum engine_cred which)
{
	if (loaded[which]) {
		if (tls_type[which] != TLS_CREDENTIAL_NONE) {
			tls_credential_delete(CONFIG_GATEWAY_ENGINE_SEC_TAG, tls_type[which]);
		}
		loaded[which] = false;
	}
	memset(buf[which], 0, sizeof(buf[which]));
	len[which] = 0;
}

/* Read one credential from Protected Storage into its buffer and register it. */
static void load(enum engine_cred which)
{
	struct psa_storage_info_t info;
	size_t got = 0;
	psa_status_t st;
	int err;

	unload(which);

	st = psa_ps_get_info(UID_BASE + which, &info);
	if (st == PSA_ERROR_DOES_NOT_EXIST) {
		return;
	}
	if (st != PSA_SUCCESS || info.size == 0 || info.size > CONFIG_GATEWAY_ENGINE_CRED_MAX) {
		LOG_ERR("Engine %s: unusable in storage (%d, %u bytes)", names[which], (int)st,
			(unsigned)info.size);
		return;
	}
	st = psa_ps_get(UID_BASE + which, 0, info.size, buf[which], &got);
	if (st != PSA_SUCCESS || got != info.size) {
		LOG_ERR("Engine %s: read failed (%d)", names[which], (int)st);
		unload(which);
		return;
	}
	buf[which][got] = '\0';
	len[which] = got;

	err = tls_type[which] == TLS_CREDENTIAL_NONE
		      ? 0
		      : tls_credential_add(CONFIG_GATEWAY_ENGINE_SEC_TAG, tls_type[which], buf[which],
					   got + 1);
	if (err) {
		LOG_ERR("Engine %s: TLS store add failed (%d)", names[which], err);
		unload(which);
		return;
	}
	loaded[which] = true;
}

static void count_boot(void)
{
	uint32_t stored = 0;
	size_t got = 0;
	psa_status_t st = psa_ps_get(UID_BOOT_COUNT, 0, sizeof(stored), &stored, &got);

	if (st != PSA_SUCCESS || got != sizeof(stored)) {
		stored = 0; /* first boot, or storage was erased */
	}
	boot_count = stored + 1;
	st = psa_ps_set(UID_BOOT_COUNT, sizeof(boot_count), &boot_count, PSA_STORAGE_FLAG_NONE);
	if (st != PSA_SUCCESS) {
		/* Batch ids could repeat after a reboot; the engine would then
		 * ignore new batches as duplicates. Make that visible.
		 */
		LOG_ERR("Boot counter not saved (%d)", (int)st);
	}
}

void engine_creds_init(void)
{
	k_mutex_lock(&lock, K_FOREVER);
	count_boot();
	for (int i = 0; i < ENGINE_CRED_COUNT; i++) {
		load(i);
	}
	k_mutex_unlock(&lock);

	if (engine_creds_ready()) {
		LOG_INF("Engine credentials loaded (boot %u)", boot_count);
	} else {
		LOG_WRN("Engine credentials missing: provision with \"engine cred\" (debug build)");
	}
}

bool engine_creds_ready(void)
{
	return loaded[ENGINE_CRED_CA] && loaded[ENGINE_CRED_CERT] && loaded[ENGINE_CRED_KEY];
}

const char *engine_creds_pem(enum engine_cred which, size_t *pem_len)
{
	if (which >= ENGINE_CRED_COUNT || !loaded[which]) {
		return NULL;
	}
	*pem_len = len[which] + 1; /* with the NUL */
	return buf[which];
}

size_t engine_creds_size(enum engine_cred which)
{
	return which < ENGINE_CRED_COUNT ? len[which] : 0;
}

uint32_t engine_boot_count(void)
{
	return boot_count;
}

int engine_creds_store(enum engine_cred which, const char *pem, size_t pem_len)
{
	psa_status_t st;

	if (which >= ENGINE_CRED_COUNT || pem_len == 0 || pem_len > CONFIG_GATEWAY_ENGINE_CRED_MAX) {
		return -EINVAL;
	}
	if (strstr(pem, "-----BEGIN ") == NULL) {
		return -EINVAL; /* the TLS stack is given PEM */
	}
	k_mutex_lock(&lock, K_FOREVER);
	st = psa_ps_set(UID_BASE + which, pem_len, pem, PSA_STORAGE_FLAG_NONE);
	if (st == PSA_SUCCESS) {
		load(which);
	}
	k_mutex_unlock(&lock);

	if (st != PSA_SUCCESS) {
		LOG_ERR("Engine %s: store failed (%d)", names[which], (int)st);
		return -EIO;
	}
	return loaded[which] ? 0 : -EIO;
}

int engine_creds_delete(void)
{
	int err = 0;

	k_mutex_lock(&lock, K_FOREVER);
	for (int i = 0; i < ENGINE_CRED_COUNT; i++) {
		psa_status_t st = psa_ps_remove(UID_BASE + i);

		if (st != PSA_SUCCESS && st != PSA_ERROR_DOES_NOT_EXIST) {
			err = -EIO;
		}
		unload(i);
	}
	k_mutex_unlock(&lock);
	return err;
}
