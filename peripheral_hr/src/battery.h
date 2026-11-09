#pragma once

/* Call once a second: reports USB plug-in to Memfault's battery metrics and
 * refreshes the Battery Service level once a minute while on battery.
 */
void battery_poll(void);
