/* See net.h. */

#include "net.h"

#include <zephyr/logging/log.h>
#include <zephyr/net/conn_mgr_connectivity.h>
#include <zephyr/net/net_mgmt.h>

#include "uplink/uplink.h"

LOG_MODULE_REGISTER(net, LOG_LEVEL_INF);

static struct net_mgmt_event_callback l4_cb;

static void l4_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
			     struct net_if *iface)
{
	if (event == NET_EVENT_L4_CONNECTED) {
		LOG_INF("Network connected");
		uplink_set_online(true);
	} else if (event == NET_EVENT_L4_DISCONNECTED) {
		LOG_INF("Network disconnected");
		uplink_set_online(false);
	}
}

int net_start(void)
{
	int err;

	net_mgmt_init_event_callback(&l4_cb, l4_event_handler,
				     NET_EVENT_L4_CONNECTED | NET_EVENT_L4_DISCONNECTED);
	net_mgmt_add_event_callback(&l4_cb);

	err = conn_mgr_all_if_up(true);
	if (err) {
		LOG_ERR("Network interface up failed (err %d)", err);
		return err;
	}

	/* Connects using the stored Wi-Fi credentials */
	err = conn_mgr_all_if_connect(true);
	if (err) {
		LOG_ERR("Wi-Fi connect failed (err %d)", err);
		return err;
	}

	LOG_INF("Wi-Fi connecting");
	return 0;
}
