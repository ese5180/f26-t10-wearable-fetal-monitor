/* See mflt_identity.h for why this is safe across threads. */

#include "mflt_identity.h"

#include <string.h>
#include <zephyr/kernel.h>
#include <memfault/core/platform/device_info.h>
#include <memfault/http/http_client.h>

#include "uplink.h"

/* Written and read only on the uplink thread. */
static const struct mflt_identity *active;

static void device_info_hook(sMemfaultDeviceInfo *info)
{
	memfault_platform_get_device_info(info);

	if (k_current_get() != uplink_thread() || active == NULL) {
		return; /* the gateway itself */
	}

	info->device_serial = active->serial;

	if (active->ota_info_valid) {
		info->hardware_version = active->hw_version;
		info->software_type = active->sw_type;
		info->software_version = active->sw_version;
	}
}

void mflt_identity_init(void)
{
	g_mflt_http_client_config.get_device_info = device_info_hook;
}

int mflt_as(const struct mflt_identity *id, int (*fn)(void *arg), void *arg)
{
	__ASSERT(k_current_get() == uplink_thread(), "mflt_as() outside the uplink thread");
	__ASSERT(active == NULL, "mflt_as() is not reentrant");

	const char *gateway_key = g_mflt_http_client_config.api_key;

	if (id->project_key[0] != '\0' && strcmp(id->project_key, gateway_key) != 0) {
		g_mflt_http_client_config.api_key = id->project_key;
	}
	active = id;

	int rv = fn(arg);

	active = NULL;
	g_mflt_http_client_config.api_key = gateway_key;

	return rv;
}
