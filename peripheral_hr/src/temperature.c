/*
 * Ambient temperature from a BME280 on the XIAO's I2C pins (D4 = SDA,
 * D5 = SCL; see boards/xiao_ble_nrf52840_sense.overlay), recorded in Memfault
 * as temperature_f (degrees Fahrenheit, one decimal place).
 *
 * If the sensor is missing or failed to start at boot, the metric is simply
 * left out of the heartbeat.
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>

#include <memfault/metrics/metrics.h>

#include "temperature.h"

/* How often the sensor is read, in temperature_poll() calls (1 s each) */
#define TEMP_READ_PERIOD 60

static const struct device *const bme280 = DEVICE_DT_GET_ONE(bosch_bme280);

void temperature_poll(void)
{
	static uint32_t calls;
	static bool reported_missing;
	struct sensor_value temp_c;
	int64_t temp_c_micro;
	int32_t temp_f_tenths;
	int err;

	if ((calls++ % TEMP_READ_PERIOD) != 0) {
		return;
	}

	if (!device_is_ready(bme280)) {
		if (!reported_missing) {
			printk("BME280 not found, temperature_f not recorded\n");
			reported_missing = true;
		}
		return;
	}

	err = sensor_sample_fetch(bme280);
	if (!err) {
		err = sensor_channel_get(bme280, SENSOR_CHAN_AMBIENT_TEMP, &temp_c);
	}
	if (err) {
		printk("BME280 read failed (err %d)\n", err);
		return;
	}

	/* F = C * 9/5 + 32, in tenths of a degree (scale 10 in the .def) */
	temp_c_micro = sensor_value_to_micro(&temp_c);
	temp_f_tenths = (int32_t)((temp_c_micro * 9 / 5 + 32000000) / 100000);

	err = MEMFAULT_METRIC_SET_SIGNED(temperature_f, temp_f_tenths);
	if (err) {
		printk("Failed to set temperature_f memfault metric (err %d)\n", err);
	}
}
