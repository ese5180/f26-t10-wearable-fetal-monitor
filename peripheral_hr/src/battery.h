
#ifndef BATTERY_H
#define BATTERY_H

#include <stdint.h>

/* Initialize the GPIO and ADC hardware */
int battery_init(void);

/* Read the battery measurement node, in millivolts */
int battery_read_mv(int32_t *voltage_mv);

#endif
