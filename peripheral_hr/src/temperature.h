#pragma once

/* Call once a second: reads the BME280 once a minute into the temperature_f
 * Memfault metric.
 */
void temperature_poll(void);
