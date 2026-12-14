#pragma once

/* the APLL is not used in these runs (the plan is the 160 MHz PLL or the XTAL) */
static inline void periph_rtc_apll_acquire(void) {}
static inline void periph_rtc_apll_release(void) {}
