/*
 * Gateway: relays XIAO wearables to nRF Cloud (Memfault) over Wi-Fi.
 *
 *   ble/     Bluetooth central and GATT clients (MDS, heart rate, SMP)
 *   xiao/    registry of XIAOs, and XIAO firmware updates
 *   uplink/  the uplink thread: all HTTPS to Memfault, telemetry relay,
 *            fetal heart rate batches to the integration engine
 *   net.c    Wi-Fi;  time_sync.c  SNTP + Current Time Service;
 *   metrics.c  heartbeat metrics
 *
 * See README.md in this directory for how the pieces fit together.
 */

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <app_version.h>

#include "ble/central.h"
#include "net.h"
#include "time_sync.h"
#include "uplink/engine_creds.h"
#include "uplink/uplink.h"
#include "uplink/vitals.h"
#include "xiao/xiao.h"
#include "xiao/xiao_ota.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

int main(void)
{
	int err;

	printk("Gateway v%s\n", APP_VERSION_STRING);

	// CS: creates the uplink work queue and sets up the hook for Memfault's get_device_info
	// The hook uses the thread it's called from to determine which device's info to send to Memfault (a XIAO or the gateway)
	uplink_init();
	// CS: sets up an array of xiao structs holding the BLE link (the BLE connection with the xiao, the GATT clients so SMP, MDS, and fetal heart rate), 
	// Memfault ID, and OTA
	// A BLE link represents the active connection whereas the xiao struct contains data that must persist (such as remaining MDS work)
	xiao_registry_init();

	// Gateway's mutual-TLS credentials for the integration engine, from TF-M
	// Protected Storage; then the periodic fetal heart rate batches
	engine_creds_init();
	vitals_init();

	// CS: initializes the BLE transport for SMP (simple management protocol) and DFU for SMP. SMP is just for DFU.
	err = xiao_ota_init();
	if (err) {
		LOG_ERR("XIAO OTA init failed (err %d), updates disabled", err);
	}

	err = bt_enable(NULL);
	if (err) {
		LOG_ERR("Bluetooth init failed (err %d)", err);
		return 0;
	}

	// Sets up the BLE current time service that notifies XIAO's with the current time
	err = time_sync_init();
	if (err) {
		LOG_ERR("Current Time Service init failed (err %d)", err);
	}

	// CS: starts scanning for XIAOs
	err = central_start();
	if (err) {
		LOG_ERR("Scanning failed to start (err %d)", err);
	}

	// Connects to the Wi-Fi network
	net_start();
	return 0;
}
