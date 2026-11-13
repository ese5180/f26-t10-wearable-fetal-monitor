/*
 * Which device a Memfault HTTP request is for.
 *
 * The gateway's Memfault SDK builds every request (chunk upload, release
 * query) from memfault_http_get_device_info() and the project key in
 * g_mflt_http_client_config. To send a XIAO's data or ask about a XIAO's
 * release, the gateway temporarily acts "as" that XIAO with mflt_as().
 *
 * How it stays safe:
 *  - The get_device_info hook is installed once at boot and never swapped.
 *    It returns the XIAO's identity only when called on the uplink thread
 *    inside mflt_as(). Every other thread (e.g. the debug shell's
 *    "mflt post_chunks") still gets the gateway's identity.
 *  - mflt_as() always restores the gateway identity before it returns, so
 *    no error path can leave a XIAO identity behind.
 *  - The project key is a plain global with no hook, so it is only swapped
 *    when the XIAO's key differs from the gateway's (today they are the same
 *    nRF Cloud project, so it never is).
 */
#pragma once

#include <stdbool.h>

#define MFLT_ID_STR_MAX 48

struct mflt_identity {
	/* From the XIAO's MDS characteristics. Enough to upload its chunks. */
	char serial[MFLT_ID_STR_MAX];
	char project_key[MFLT_ID_STR_MAX];

	/* From the XIAO's Memfault MCUmgr group (SMP group 128). Needed to ask
	 * Memfault for the XIAO's release. Only valid when ota_info_valid.
	 */
	bool ota_info_valid;
	char hw_version[MFLT_ID_STR_MAX];
	char sw_type[MFLT_ID_STR_MAX];
	char sw_version[MFLT_ID_STR_MAX];
};

/* Install the device-info hook. Call once, from the uplink thread's setup. */
void mflt_identity_init(void);

/*
 * Run fn(arg) with every Memfault HTTP request attributed to id.
 * Uplink thread only, not reentrant. Returns fn's return value.
 */
int mflt_as(const struct mflt_identity *id, int (*fn)(void *arg), void *arg);
