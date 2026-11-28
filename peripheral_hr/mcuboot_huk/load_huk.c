/*
 * MCUboot hook: load the XIAO's hardware unique key (HUK) into the
 * CryptoCell and lock its flash page, before the app runs.
 *
 * The nRF52840 has no key storage of its own. NCS keeps the HUK in a flash
 * page (hw_unique_key_partition, boards/xiao_ble_mcuboot_partitions.dtsi);
 * the first bootloader of the chain copies it into the CryptoCell's KDR
 * register, which keeps it until the next reset, then denies all access to
 * that page (ACL) until the next reset. The app can then derive keys from
 * the HUK (NCS trusted storage, src/wearable_creds.c) but can't read it.
 * Same as NCS's NSIB bootloader (samples/bootloader); here MCUboot is the
 * first NCS bootloader (the UF2 bootloader before it doesn't touch the
 * CryptoCell or this page).
 *
 * The app writes a random key on its first run (and reboots), so a blank
 * or foreign page is left alone here.
 */

#include <string.h>
#include <zephyr/init.h>
#include <zephyr/storage/flash_map.h>
#include <hw_unique_key.h>

#define HUK_ADDR PARTITION_ADDRESS(hw_unique_key_partition)

/* Header NCS writes in front of the key (lib/hw_unique_key/hw_unique_key_cc3xx_acl.c) */
static const uint32_t huk_magic[4] = {0xAD6DB556, 0xB56A5BAB, 0xDA5AAB55, 0x5AAD55AB};

static int load_huk(void)
{
	/* hw_unique_key_load_kdr() only compares the first byte of the
	 * header; check all of it
	 */
	if (memcmp((const void *)HUK_ADDR, huk_magic, sizeof(huk_magic)) != 0) {
		return 0; /* no key yet: the app writes one */
	}
	(void)hw_unique_key_load_kdr(); /* loads, then locks the page */
	return 0;
}

SYS_INIT(load_huk, PRE_KERNEL_2, 0);
