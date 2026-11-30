/*
 * XIAO firmware updates, driven by the gateway (no phone needed).
 *
 * Only one XIAO is updated at a time: fota_download and the SMP client
 * (dfu_target_smp) are single instances, and the gateway's own FOTA uses the
 * same fota_download. Other XIAOs that need an update wait in a queue, and
 * their telemetry keeps flowing meanwhile.
 *
 * Per XIAO:
 *
 *   IDLE ──check finds a release──▶ QUEUED ──its turn──▶ ACTIVE
 *     ▲                                                   │ image streamed from
 *     │                                                   │ Memfault to the XIAO
 *     │                                                   ▼ over SMP, then reset
 *     └──── confirmed (new version) / reverted ──── REBOOTING (wait to reconnect)
 *
 * A "check" reads the XIAO's hardware version, software type and version
 * over SMP (Memfault group 128) and asks Memfault for a release as that
 * XIAO. The download URL is fetched again right before ACTIVE because
 * Memfault's URLs expire.
 *
 * MCUboot runs the new image in test mode. The gateway confirms it once the
 * XIAO reconnects reporting the new version. If it comes back on the old
 * version, MCUboot reverted it, and the gateway won't retry that update for
 * CONFIG_GATEWAY_XIAO_OTA_REVERT_BACKOFF_SECS.
 *
 * Everything here runs on the uplink thread; the Bluetooth callbacks only
 * set event flags and submit work.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>

#include "../uplink/mflt_identity.h"

struct xiao;

enum xiao_ota_state {
	XIAO_OTA_IDLE,
	XIAO_OTA_QUEUED,
	XIAO_OTA_ACTIVE,
	XIAO_OTA_REBOOTING,
};

struct xiao_ota {
	/* EVT_* bits (xiao_ota.c), set from Bluetooth callbacks and the shell */
	atomic_t events;

	/* Uplink thread only */
	enum xiao_ota_state state;
	/* Start this update even with automatic updates off ("xiao ota start") */
	bool approved;
	int64_t next_check_ms;
	int64_t queued_at_ms;
	int64_t reboot_deadline_ms;
	/* REBOOTING: the link dropped since the reset command, so the next
	 * connection runs the new (or reverted) image, not the old one
	 */
	bool reboot_seen;
	char version_before[MFLT_ID_STR_MAX];
	/* An update from this version reverted; don't retry until hold_until_ms */
	char held_version[MFLT_ID_STR_MAX];
	int64_t hold_until_ms;
};

/* Call after the SMP transport is registered (smp_transport_init()). */
int xiao_ota_init(void);

/* Bluetooth callbacks: the XIAO is ready for SMP / has disconnected. */
void xiao_ota_device_ready(struct xiao *dev);
void xiao_ota_device_lost(struct xiao *dev);

/* Uplink thread: periodic tick; makes every connected XIAO due for a check. */
void xiao_ota_tick(void);

/* Uplink thread: an update is downloading or waiting for a XIAO to reboot. */
bool xiao_ota_busy(void);

/* Registry: whether a disconnected XIAO's record can be reused. */
bool xiao_ota_can_forget(const struct xiao *dev);

/*
 * Automatic updates: when off, XIAOs are still checked for releases (and
 * show as "queued"), but an update only starts once approved with
 * xiao_ota_request_start(). Confirming an update that was already sent stays
 * automatic. Starts as CONFIG_GATEWAY_XIAO_OTA_AUTO. Any thread.
 */
void xiao_ota_set_auto(bool on);
bool xiao_ota_get_auto(void);

/* Any thread (the shell): check this XIAO for a release now. */
void xiao_ota_request_check(struct xiao *dev);

/* Any thread (the shell): approve this XIAO's update, checking first if it
 * hasn't been found yet.
 */
void xiao_ota_request_start(struct xiao *dev);

const char *xiao_ota_state_str(enum xiao_ota_state state);
