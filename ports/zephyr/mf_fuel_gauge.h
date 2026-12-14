/*
 * The battery percent from a model of the cell, on top of Nordic's nRF Fuel Gauge library, in place of the voltage curve.
 *
 * The library (nrfxlib/nrf_fuel_gauge, LicenseRef-Nordic-5-Clause: a binary for Nordic SoCs, used here on the Clip's nRF5340) takes the
 * measured voltage, current and temperature and a model of the cell, and returns a state of charge that follows the charge that has
 * flowed, not the voltage alone, so a load step does not read as a drop of charge. The model is Seeed's profile of the Clip's own 240 mAh
 * cell (`battery_model.inc` in the reSpeaker_Clip module, the same data the factory firmware uses); it is included from the module at build
 * time and not copied here.
 *
 * This file is plain C over the library's API, so the tests (tests/zephyr/fuelgauge, on native_sim) compile it against a stand in for that API. Its conventions are the lesson of reading Seeed's driver of the library: the library wants a
 * NEGATIVE current while CHARGING (Zephyr's sensor API reports negative while discharging), and a low power period is told its known
 * average current (nrf_fuel_gauge_idle_set) rather than fed one snapshot of the processor running.
 */
#ifndef MF_FUEL_GAUGE_H
#define MF_FUEL_GAUGE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
	MF_FG_CHARGE_IDLE,
	MF_FG_CHARGE_TRICKLE,
	MF_FG_CHARGE_CC,
	MF_FG_CHARGE_CV,
	MF_FG_CHARGE_COMPLETE,
} mf_fg_charge_t;

typedef struct {
	int mv;                       /* the cell's terminal voltage */
	int ma_into_cell;             /* positive while charging, negative while discharging (the sensor API's convention is the opposite of the library's) */
	int temp_dc;                  /* temperature in tenths of a degree Celsius */
	mf_fg_charge_t charge;        /* what the charger reports */
	bool vbus;                    /* USB power present */
	bool idle;                    /* nothing is recording, uploading or charging: the current sample is one reading of the processor awake and is not used */
} mf_fg_sample_t;

/* The average current the wearable draws asleep (the Clip: about 350 microamps at 3.7 V, measured by Seeed), fed to the library for idle samples */
#define MF_FG_IDLE_UA 350

/* Starts the library from the first reading (the charge limits the charger is set to, in mA, for its time to full model; 0 when unknown). */
int mf_fg_init(const mf_fg_sample_t *first, int charge_limit_ma);

/* One reading, `dt_ms` after the previous one. Returns the state of charge 0 to 100, or a negative errno when the library is not running. */
int mf_fg_update(const mf_fg_sample_t *s, uint32_t dt_ms);

bool mf_fg_running(void);

#endif
