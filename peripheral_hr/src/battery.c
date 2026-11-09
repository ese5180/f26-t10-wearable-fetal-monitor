/*
 * Battery state of charge for the XIAO BLE, for Memfault's battery metrics
 * (CONFIG_MEMFAULT_METRICS_BATTERY_ENABLE: battery_soc_pct,
 * battery_soc_pct_drop, battery_discharge_duration_ms) and the Bluetooth
 * Battery Service.
 *
 * The battery voltage is read on P0.31 (AIN7) through the board's
 * 1 MOhm / 510 kOhm divider, which P0.14 holds enabled (see
 * boards/xiao_ble_nrf52840_sense.overlay).
 *
 * The battery can only charge while USB is plugged in, so USB power (VBUS)
 * counts as "not discharging" and the voltage isn't measured then: it would
 * show the charger's voltage, not the battery's, and with no battery at all
 * there is nothing to measure. Memfault drops the SoC for those heartbeats and
 * leaves any interval that included charging out of its discharge metrics.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/bluetooth/services/bas.h>
#include <hal/nrf_power.h>

#include <memfault/config.h>
#include <memfault/metrics/battery.h>
#include <memfault/metrics/platform/battery.h>

#include "battery.h"

/* Divider: battery voltage = ADC voltage * (1000k + 510k) / 510k */
#define VBAT_DIVIDER_FULL    151
#define VBAT_DIVIDER_OUTPUT  51

/* Below this the reading isn't a working LiPo (the board would have browned out) */
#define VBAT_MIN_VALID_MV    2500

/* How often the Battery Service level is refreshed, in battery_poll() calls (1 s each) */
#define BAS_UPDATE_PERIOD    60

static const struct adc_dt_spec vbat_adc = ADC_DT_SPEC_GET(DT_PATH(zephyr_user));

/* Memfault reads the SoC from the system workqueue, the main loop from main() */
static K_MUTEX_DEFINE(vbat_lock);

/* Typical single-cell LiPo discharge curve, linearly interpolated */
static const struct {
	uint16_t mv;
	uint8_t pct;
} lipo_curve[] = {
	{ 4200, 100 }, { 4100, 90 }, { 4000, 80 }, { 3900, 65 }, { 3800, 45 },
	{ 3750, 30 },  { 3700, 15 }, { 3600, 5 },  { 3300, 0 },
};

static bool usb_powered(void)
{
	return nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
}

static int vbat_read_mv(int32_t *mv)
{
	static bool configured;
	int16_t raw;
	struct adc_sequence seq = {
		.buffer = &raw,
		.buffer_size = sizeof(raw),
		/* SAADC offset calibration; its error drifts with temperature,
		 * and readings are only once a minute
		 */
		.calibrate = true,
	};
	int err;

	k_mutex_lock(&vbat_lock, K_FOREVER);

	if (!configured) {
		if (!adc_is_ready_dt(&vbat_adc)) {
			err = -ENODEV;
			goto out;
		}
		err = adc_channel_setup_dt(&vbat_adc);
		if (err) {
			goto out;
		}
		configured = true;
	}

	(void)adc_sequence_init_dt(&vbat_adc, &seq);
	err = adc_read_dt(&vbat_adc, &seq);
	if (err) {
		goto out;
	}

	*mv = MAX(raw, 0);
	err = adc_raw_to_millivolts_dt(&vbat_adc, mv);
	if (!err) {
		*mv = *mv * VBAT_DIVIDER_FULL / VBAT_DIVIDER_OUTPUT;
	}

out:
	k_mutex_unlock(&vbat_lock);
	return err;
}

static uint8_t vbat_mv_to_pct(int32_t mv)
{
	if (mv >= lipo_curve[0].mv) {
		return 100;
	}

	for (size_t i = 1; i < ARRAY_SIZE(lipo_curve); i++) {
		if (mv >= lipo_curve[i].mv) {
			int32_t hi_mv = lipo_curve[i - 1].mv, lo_mv = lipo_curve[i].mv;
			int32_t hi_pct = lipo_curve[i - 1].pct, lo_pct = lipo_curve[i].pct;

			return lo_pct + (mv - lo_mv) * (hi_pct - lo_pct) / (hi_mv - lo_mv);
		}
	}

	return 0;
}

/* State of charge in whole percent, or an error while on USB power */
static int battery_pct(uint8_t *pct)
{
	int32_t mv;

	if (usb_powered()) {
		/* Charging, or running from USB without a battery: don't measure */
		return -ENODATA;
	}

	if (vbat_read_mv(&mv) || (mv < VBAT_MIN_VALID_MV)) {
		return -EIO;
	}

	*pct = vbat_mv_to_pct(mv);
	return 0;
}

/* Called by the Memfault SDK at boot and at the end of every heartbeat */
int memfault_platform_get_stateofcharge(sMfltPlatformBatterySoc *soc)
{
	uint8_t pct = 0;
	int err = battery_pct(&pct);

	soc->discharging = !usb_powered();
	/* Memfault divides by the scale (CONFIG_MEMFAULT_METRICS_BATTERY_SOC_PCT_SCALE_VALUE,
	 * 1000 by default on Zephyr), so 25% is sent as 25000
	 */
	soc->soc = (uint32_t)pct * MEMFAULT_METRICS_BATTERY_SOC_PCT_SCALE_VALUE;

	return err;
}

void battery_poll(void)
{
	static bool was_usb_powered;
	static uint32_t calls;
	bool usb = usb_powered();
	uint8_t pct;

	/* Tell Memfault as soon as charging can start, so the current
	 * interval isn't counted as a discharge
	 */
	if (usb && !was_usb_powered) {
		memfault_metrics_battery_stopped_discharging();
	}
	was_usb_powered = usb;

	if ((calls++ % BAS_UPDATE_PERIOD) != 0) {
		return;
	}

	/* On USB the Battery Service keeps its last value */
	if (battery_pct(&pct) == 0) {
		bt_bas_set_battery_level(pct);
	}
}
