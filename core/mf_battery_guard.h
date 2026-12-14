/*
 * When a low battery may power the device off (the battery rule of Omi commit cb00122c2).
 *
 * One raw reading of the cell is not a reason to power off: a burst of the radio or the card pulls the voltage down for a moment, and on the
 * charger the cell reads low while it is filling. A power off needs MF_BATT_CRITICAL_SAMPLES readings in a row below MF_BATT_CRITICAL_MV while the
 * device is not charging. A reading at or above the limit, and any reading taken while charging, ends the run. A reading that failed is not fed in
 * at all: it neither counts nor ends the run.
 *
 * The rule is from the Omi project (MIT licence, see NOTICE: battery_guard.c of omi/firmware, written again here for this firmware).
 * Plain C, no platform header.
 */
#ifndef MF_BATTERY_GUARD_H
#define MF_BATTERY_GUARD_H

#include <stdbool.h>
#include <stdint.h>

#define MF_BATT_CRITICAL_MV 3500       /* the cell at rest is at 5 % here (ports/zephyr/mf_power.c) */
#define MF_BATT_CRITICAL_SAMPLES 3

typedef struct {
    uint8_t low;                       /* readings in a row below the limit */
} mf_battery_guard_t;

void mf_battery_guard_init(mf_battery_guard_t *g);

/* Feed one successful reading. True when the device should power off now. */
bool mf_battery_guard_feed(mf_battery_guard_t *g, uint16_t millivolts, bool charging);

#endif
