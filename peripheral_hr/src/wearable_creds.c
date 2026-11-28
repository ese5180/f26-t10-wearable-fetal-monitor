/* See wearable_creds.h. */

#include <zephyr/kernel.h>

#if defined(CONFIG_WEARABLE_SECURE_PAIRING)

#include "wearable_creds.h"

#include <errno.h>
#include <string.h>
#include <fprotect.h>
#include <hw_unique_key.h>
#include <psa/protected_storage.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>

/* Protected Storage ids: "SONIC" + index (same scheme as the gateway) */
#define UID_BASE 0x534F4E4943000100ULL

static const char *const names[WEARABLE_CRED_COUNT] = {"gca", "cert", "key"};

static char buf[WEARABLE_CRED_COUNT][CONFIG_WEARABLE_CRED_MAX + 1];
static size_t len[WEARABLE_CRED_COUNT];
static bool loaded[WEARABLE_CRED_COUNT];
static K_MUTEX_DEFINE(lock);
static bool huk_ready; /* MCUboot loaded the hardware unique key */

#define HUK_ADDR PARTITION_ADDRESS(hw_unique_key_partition)
#define HUK_LOCKED 3 /* fprotect_is_protected(): no access (as hw_unique_key_is_written()) */

/* Header NCS writes in front of the key (lib/hw_unique_key/hw_unique_key_cc3xx_acl.c) */
static const uint32_t huk_magic[4] = {0xAD6DB556, 0xB56A5BAB, 0xDA5AAB55, 0x5AAD55AB};

void wearable_creds_boot(void)
{
	const struct flash_area *fa;
	int err;

	if (fprotect_is_protected(HUK_ADDR) == HUK_LOCKED) {
		huk_ready = true; /* MCUboot loaded it into the CryptoCell and locked it */
		return;
	}
	if (memcmp((const void *)HUK_ADDR, huk_magic, sizeof(huk_magic)) == 0) {
		/* Written but not loaded: this MCUboot doesn't have the hook.
		 * Don't touch storage (keys derived now would be wrong later).
		 */
		printk("Hardware unique key not loaded: flash merged.uf2 (MCUboot with "
		       "mcuboot_huk). Secure pairing disabled.\n");
		return;
	}
	/* First run: the page is blank or holds leftovers. Write a random key
	 * and restart, so MCUboot loads it. (If this image is an unconfirmed
	 * MCUmgr test boot, the restart reverts it; flash merged.uf2 instead.)
	 */
	printk("Creating the hardware unique key, then restarting\n");
	err = flash_area_open(PARTITION_ID(hw_unique_key_partition), &fa);
	if (!err) {
		err = flash_area_erase(fa, 0, fa->fa_size);
		flash_area_close(fa);
	}
	if (!err) {
		err = hw_unique_key_write_random();
	}
	if (err) {
		printk("Creating the hardware unique key failed (%d). Secure pairing disabled.\n",
		       err);
		return;
	}
	sys_reboot(SYS_REBOOT_COLD);
}

const char *wearable_cred_name(enum wearable_cred which)
{
	return which < WEARABLE_CRED_COUNT ? names[which] : "?";
}

static void unload(enum wearable_cred which)
{
	memset(buf[which], 0, sizeof(buf[which]));
	len[which] = 0;
	loaded[which] = false;
}

static void load(enum wearable_cred which)
{
	struct psa_storage_info_t info;
	size_t got = 0;
	psa_status_t st;

	unload(which);
	st = psa_ps_get_info(UID_BASE + which, &info);
	if (st == PSA_ERROR_DOES_NOT_EXIST) {
		return;
	}
	if (st != PSA_SUCCESS || info.size == 0 || info.size > CONFIG_WEARABLE_CRED_MAX) {
		printk("Auth %s: unusable in storage (%d)\n", names[which], (int)st);
		return;
	}
	st = psa_ps_get(UID_BASE + which, 0, info.size, buf[which], &got);
	if (st != PSA_SUCCESS || got != info.size) {
		printk("Auth %s: read failed (%d)\n", names[which], (int)st);
		unload(which);
		return;
	}
	buf[which][got] = '\0';
	len[which] = got;
	loaded[which] = true;
}

void wearable_creds_init(void)
{
	if (!huk_ready) {
		printk("Secure pairing credentials unavailable (no hardware unique key)\n");
		return;
	}
	k_mutex_lock(&lock, K_FOREVER);
	for (int i = 0; i < WEARABLE_CRED_COUNT; i++) {
		load(i);
	}
	k_mutex_unlock(&lock);
	printk("Secure pairing credentials %s\n",
	       wearable_creds_ready() ? "loaded" : "missing: provision with \"auth cred\"");
}

bool wearable_creds_ready(void)
{
	return loaded[WEARABLE_CRED_GATEWAY_CA] && loaded[WEARABLE_CRED_CERT] &&
	       loaded[WEARABLE_CRED_KEY];
}

const char *wearable_creds_pem(enum wearable_cred which, size_t *pem_len)
{
	if (which >= WEARABLE_CRED_COUNT || !loaded[which]) {
		return NULL;
	}
	*pem_len = len[which] + 1; /* with the NUL */
	return buf[which];
}

int wearable_creds_store(enum wearable_cred which, const char *pem, size_t pem_len)
{
	psa_status_t st;

	if (!huk_ready) {
		return -EACCES;
	}
	if (which >= WEARABLE_CRED_COUNT || pem_len == 0 || pem_len > CONFIG_WEARABLE_CRED_MAX ||
	    strstr(pem, "-----BEGIN ") == NULL) {
		return -EINVAL;
	}
	k_mutex_lock(&lock, K_FOREVER);
	st = psa_ps_set(UID_BASE + which, pem_len, pem, PSA_STORAGE_FLAG_NONE);
	if (st == PSA_SUCCESS) {
		load(which);
	}
	k_mutex_unlock(&lock);
	if (st != PSA_SUCCESS) {
		printk("Auth %s: store failed (%d)\n", names[which], (int)st);
		return -EIO;
	}
	return loaded[which] ? 0 : -EIO;
}

int wearable_creds_delete(void)
{
	int err = 0;

	if (!huk_ready) {
		return -EACCES;
	}
	k_mutex_lock(&lock, K_FOREVER);
	for (int i = 0; i < WEARABLE_CRED_COUNT; i++) {
		psa_status_t st = psa_ps_remove(UID_BASE + i);

		if (st != PSA_SUCCESS && st != PSA_ERROR_DOES_NOT_EXIST) {
			err = -EIO;
		}
		unload(i);
	}
	k_mutex_unlock(&lock);
	return err;
}

#endif /* CONFIG_WEARABLE_SECURE_PAIRING */
