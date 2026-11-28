/* See led_status.h. */

#include "led_status.h"

#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "fhr.h"

#define LED_NODE DT_ALIAS(led2) /* blue */

#if DT_NODE_HAS_STATUS_OKAY(LED_NODE)

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(LED_NODE, gpios);
static atomic_t failed_until_s;
static bool on;

static void update(struct k_timer *t)
{
	int64_t now_s = k_uptime_get() / 1000;

	if (fhr_streaming()) {
		on = true;
	} else if (now_s < atomic_get(&failed_until_s)) {
		on = false;
	} else {
		on = !on; /* toggles every period: blinking */
	}
	gpio_pin_set_dt(&led, on);
}
static K_TIMER_DEFINE(timer, update, NULL);

void led_status_init(void)
{
	if (!gpio_is_ready_dt(&led) || gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE)) {
		printk("Status LED not available\n");
		return;
	}
	k_timer_start(&timer, K_MSEC(500), K_MSEC(500));
}

void led_status_failed(void)
{
	atomic_set(&failed_until_s, k_uptime_get() / 1000 + CONFIG_WEARABLE_LED_FAILED_SECS);
}

#else

void led_status_init(void)
{
}

void led_status_failed(void)
{
}

#endif
