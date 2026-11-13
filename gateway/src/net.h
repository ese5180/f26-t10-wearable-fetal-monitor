/*
 * Wi-Fi: connect with the stored credentials and tell the uplink thread when
 * the Internet is reachable (conn_mgr L4 events). Reconnects are handled
 * by the connection manager.
 */
#pragma once

int net_start(void);
