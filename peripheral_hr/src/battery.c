
#include "battery.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>

#define USER_NODE DT_PATH(zephyr_user)

/* P0.31 ADC input */
static const struct adc_dt_spec battery_adc =
    ADC_DT_SPEC_GET_BY_IDX(USER_NODE, 0);

/* P0.14 battery measurement enable */
static const struct gpio_dt_spec battery_en =
    GPIO_DT_SPEC_GET(USER_NODE, battery_enable_gpios);

/*
 * XIAO battery voltage divider:
 * R1 = 1000 kOhm
 * R2 = 510 kOhm
 */
#define R1_KOHM 1000
#define R2_KOHM 510

int battery_init(void)
{
    int err;

    if (!gpio_is_ready_dt(&battery_en)) {
        return -ENODEV;
    }

    if (!adc_is_ready_dt(&battery_adc)) {
        return -ENODEV;
    }

    /*
     * Configure P0.14 as a LOW output.
     * This enables the battery sensing circuit.
     *
     * GPIO_OUTPUT_INACTIVE corresponds to LOW
     * because GPIO_ACTIVE_HIGH is specified in
     * the devicetree overlay.
     */
    err = gpio_pin_configure_dt(
        &battery_en,
        GPIO_OUTPUT_INACTIVE
    );

    if (err) {
        return err;
    }

    err = adc_channel_setup_dt(&battery_adc);

    if (err) {
        return err;
    }

    return 0;
}

int battery_read_mv(int32_t *voltage_mv)
{
    int err;
    int16_t sample = 0;
    int32_t adc_mv;

    if (voltage_mv == NULL) {
        return -EINVAL;
    }

    struct adc_sequence sequence = {
        .buffer = &sample,
        .buffer_size = sizeof(sample),
    };

    err = adc_sequence_init_dt(
        &battery_adc,
        &sequence
    );

    if (err) {
        return err;
    }

    err = adc_read(battery_adc.dev, &sequence);

    if (err) {
        return err;
    }

    adc_mv = sample;

    err = adc_raw_to_millivolts_dt(
        &battery_adc,
        &adc_mv
    );

    if (err) {
        return err;
    }

    /* Reject invalid negative ADC readings */
    if (adc_mv < 0) {
        return -ERANGE;
    }

    /* Undo the resistor divider */
    *voltage_mv =
        (adc_mv * (R1_KOHM + R2_KOHM))
        / R2_KOHM;

    return 0;
}
