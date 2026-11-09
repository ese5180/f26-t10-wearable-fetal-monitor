/*
 * Overrides for the Memfault SDK defaults in
 * <NCS>/modules/lib/memfault-firmware-sdk/components/include/memfault/default_config.h
 */

#pragma once

/* Send the full 20-byte GNU Build ID with each event instead of the 6-byte
 * default, so nRF Cloud matches it exactly against the uploaded zephyr.elf.
 */
#define MEMFAULT_EVENT_INCLUDED_BUILD_ID_SIZE_BYTES 20
