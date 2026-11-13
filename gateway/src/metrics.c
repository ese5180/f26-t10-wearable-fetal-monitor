/*
 * Gateway heartbeat metrics (defined in memfault_metrics_heartbeat_config.def).
 *
 * Gauges are set here, when each heartbeat is collected, instead of on a
 * timer. Counters (relay_*, xiao_ota_*) are added where they happen.
 * This replaces NCS's version of the hook
 * (CONFIG_MEMFAULT_NCS_IMPLEMENT_METRICS_COLLECTION=n), so it calls NCS's
 * collection too.
 */

#include <memfault/metrics/metrics.h>
#include <memfault_ncs.h>

#include "xiao/xiao.h"

void memfault_metrics_heartbeat_collect_data(void)
{
	size_t connected = xiao_connected_count();

	memfault_ncs_metrics_collect_data();

	MEMFAULT_METRIC_SET_UNSIGNED(xiao_connected_count, connected);
	MEMFAULT_METRIC_SET_UNSIGNED(gateway_ble_connected, connected > 0 ? 1 : 0);
}
