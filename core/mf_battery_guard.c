#include "mf_battery_guard.h"

void mf_battery_guard_init(mf_battery_guard_t *g)
{
    g->low = 0;
}

bool mf_battery_guard_feed(mf_battery_guard_t *g, uint16_t millivolts, bool charging)
{
    if (charging || millivolts >= MF_BATT_CRITICAL_MV) {
        g->low = 0;
        return false;
    }
    if (g->low < MF_BATT_CRITICAL_SAMPLES) {
        g->low++;
    }
    return g->low >= MF_BATT_CRITICAL_SAMPLES;
}
