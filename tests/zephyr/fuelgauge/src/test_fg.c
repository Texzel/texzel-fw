/*
 * the port's fuel gauge wrapper (ports/zephyr/mf_fuel_gauge.c) against a stand in for the library's API (stub/), on native_sim.
 * Nordic's library is not built or run here (its licence allows use with a Nordic circuit only, docs/licences.md). What this proves is the
 * wiring, which is where a gauge goes wrong: units (millivolts to volts, tenths of a degree to degrees, milliseconds to seconds), the sign
 * of the current (the library wants negative while charging), the idle feed, the charge state, the clamp, and the failure path. That the
 * model follows a real cell is the on board discharge check that waits on hardware (boards/respeaker_clip/README.md, "Battery model").
 */
#include <zephyr/ztest.h>

#include "mf_fuel_gauge.h"
#include "stub.h"

static mf_fg_sample_t sample(int mv, int ma_into_cell, bool idle)
{
	return (mf_fg_sample_t){.mv = mv, .ma_into_cell = ma_into_cell, .temp_dc = 215, .charge = MF_FG_CHARGE_IDLE, .vbus = false, .idle = idle};
}

static void before(void *f)
{
	ARG_UNUSED(f);
	stub_reset();
}

ZTEST_SUITE(mf_fg, NULL, NULL, before, NULL, NULL);

/* runs first (tests run in name order): the library has never started */
ZTEST(mf_fg, test_01_nothing_is_answered_before_the_library_starts)
{
	mf_fg_sample_t s = sample(3900, -10, false);

	zassert_false(mf_fg_running());
	zassert_equal(mf_fg_update(&s, 1000), -ENODEV);
	zassert_equal(stub.process_calls, 0);
}

ZTEST(mf_fg, test_02_a_failed_start_is_reported_and_leaves_it_stopped)
{
	mf_fg_sample_t s = sample(3900, -10, false);

	stub.init_rc = -22;
	zassert_equal(mf_fg_init(&s, 0), -22);
	zassert_false(mf_fg_running());
	zassert_equal(mf_fg_update(&s, 1000), -ENODEV);
}

ZTEST(mf_fg, test_03_start_converts_units_and_negates_the_charging_current)
{
	mf_fg_sample_t s = sample(4010, 150, false);          /* 4.010 V, 150 mA into the cell, 21.5 C */

	zassert_ok(mf_fg_init(&s, 0));
	zassert_true(mf_fg_running());
	zassert_within(stub.init.v0, 4.010f, 1e-4f);
	zassert_within(stub.init.i0, -0.150f, 1e-5f, "negative while charging, in amperes");
	zassert_within(stub.init.t0, 21.5f, 1e-4f);
	zassert_str_equal(stub.model_name, "stub");
}

ZTEST(mf_fg, test_04_a_discharge_is_a_positive_current_and_time_is_in_seconds)
{
	mf_fg_sample_t s = sample(3800, -25, false);
	int pct;

	zassert_ok(mf_fg_init(&s, 0));
	stub.soc = 63.7f;
	pct = mf_fg_update(&s, 60000);
	zassert_equal(pct, 63, "truncated, not rounded up");
	zassert_within(stub.proc_v, 3.800f, 1e-4f);
	zassert_within(stub.proc_i, 0.025f, 1e-5f, "positive while discharging, in amperes");
	zassert_within(stub.proc_t, 21.5f, 1e-4f);
	zassert_within(stub.proc_dt, 60.0f, 1e-4f);
	zassert_equal(stub.idle_calls, 0);
}

ZTEST(mf_fg, test_05_an_idle_sample_feeds_the_known_average_not_the_reading)
{
	mf_fg_sample_t s = sample(3750, -40, true);           /* the processor was awake for this reading */

	zassert_ok(mf_fg_init(&s, 0));
	zassert_equal(mf_fg_update(&s, 60000), 50);
	zassert_equal(stub.idle_calls, 1);
	zassert_within(stub.idle_i, MF_FG_IDLE_UA / 1e6f, 1e-8f);
	zassert_within(stub.idle_v, 3.750f, 1e-4f);
	zassert_within(stub.proc_i, MF_FG_IDLE_UA / 1e6f, 1e-8f, "process gets the average too, never the 40 mA");
}

ZTEST(mf_fg, test_06_the_percent_is_clamped_to_zero_to_one_hundred)
{
	mf_fg_sample_t s = sample(3900, -10, false);

	zassert_ok(mf_fg_init(&s, 0));
	stub.soc = -3.0f;
	zassert_equal(mf_fg_update(&s, 1000), 0);
	stub.soc = 104.0f;
	zassert_equal(mf_fg_update(&s, 1000), 100);
}

ZTEST(mf_fg, test_07_the_charger_state_and_usb_power_are_passed_on)
{
	mf_fg_sample_t s = sample(4100, 200, false);

	s.charge = MF_FG_CHARGE_CV;
	s.vbus = true;
	zassert_ok(mf_fg_init(&s, 400));
	/* init: the two limits first, then usb and the charge state */
	zassert_equal(stub.n_ext, 4);
	zassert_equal(stub.ext_type[0], NRF_FUEL_GAUGE_EXT_STATE_INFO_CHARGE_CURRENT_LIMIT);
	zassert_within(stub.ext_data[0].charge_current_limit, 0.400f, 1e-5f);
	zassert_equal(stub.ext_type[1], NRF_FUEL_GAUGE_EXT_STATE_INFO_TERM_CURRENT);
	zassert_within(stub.ext_data[1].charge_term_current, 0.040f, 1e-5f, "a tenth of the limit");
	zassert_equal(stub.ext_type[2], NRF_FUEL_GAUGE_EXT_STATE_INFO_VBUS_CONNECTED);
	zassert_equal(stub.ext_type[3], NRF_FUEL_GAUGE_EXT_STATE_INFO_CHARGE_STATE_CHANGE);
	zassert_equal(stub.ext_data[3].charge_state, NRF_FUEL_GAUGE_CHARGE_STATE_CV);

	/* unplugged and complete on the next reading */
	stub.n_ext = 0;
	s.vbus = false;
	s.charge = MF_FG_CHARGE_COMPLETE;
	(void)mf_fg_update(&s, 1000);
	zassert_equal(stub.n_ext, 2);
	zassert_equal(stub.ext_type[0], NRF_FUEL_GAUGE_EXT_STATE_INFO_VBUS_DISCONNECTED);
	zassert_equal(stub.ext_data[1].charge_state, NRF_FUEL_GAUGE_CHARGE_STATE_COMPLETE);
}

ZTEST(mf_fg, test_08_every_charger_state_maps_to_its_own)
{
	static const struct {
		mf_fg_charge_t in;
		enum nrf_fuel_gauge_charge_state out;
	} map[] = {
		{MF_FG_CHARGE_IDLE, NRF_FUEL_GAUGE_CHARGE_STATE_IDLE},
		{MF_FG_CHARGE_TRICKLE, NRF_FUEL_GAUGE_CHARGE_STATE_TRICKLE},
		{MF_FG_CHARGE_CC, NRF_FUEL_GAUGE_CHARGE_STATE_CC},
		{MF_FG_CHARGE_CV, NRF_FUEL_GAUGE_CHARGE_STATE_CV},
		{MF_FG_CHARGE_COMPLETE, NRF_FUEL_GAUGE_CHARGE_STATE_COMPLETE},
	};

	for (size_t k = 0; k < ARRAY_SIZE(map); k++) {
		mf_fg_sample_t s = sample(3900, 0, false);

		s.charge = map[k].in;
		stub_reset();
		zassert_ok(mf_fg_init(&s, 0));
		zassert_equal(stub.ext_data[1].charge_state, map[k].out, "state %d", (int)k);
	}
}
