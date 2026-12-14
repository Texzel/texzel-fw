/* SPDX-License-Identifier: Apache-2.0 (this file; the library it calls is LicenseRef-Nordic-5-Clause, see mf_fuel_gauge.h) */
#include <errno.h>

#include <nrf_fuel_gauge.h>
#include <zephyr/logging/log.h>

#include "mf_fuel_gauge.h"

LOG_MODULE_REGISTER(mf_fg, LOG_LEVEL_INF);

/* Seeed's profile of the Clip's 240 mAh cell (25 degrees Celsius only), from the reSpeaker_Clip module, not copied */
static const struct battery_model model = {
#include "battery_model.inc"
};

static bool running;

static enum nrf_fuel_gauge_charge_state charge_state(mf_fg_charge_t c)
{
	switch (c) {
	case MF_FG_CHARGE_TRICKLE:
		return NRF_FUEL_GAUGE_CHARGE_STATE_TRICKLE;
	case MF_FG_CHARGE_CC:
		return NRF_FUEL_GAUGE_CHARGE_STATE_CC;
	case MF_FG_CHARGE_CV:
		return NRF_FUEL_GAUGE_CHARGE_STATE_CV;
	case MF_FG_CHARGE_COMPLETE:
		return NRF_FUEL_GAUGE_CHARGE_STATE_COMPLETE;
	default:
		return NRF_FUEL_GAUGE_CHARGE_STATE_IDLE;
	}
}

static void inform(const mf_fg_sample_t *s)
{
	union nrf_fuel_gauge_ext_state_info_data d = {.charge_state = charge_state(s->charge)};

	(void)nrf_fuel_gauge_ext_state_update(s->vbus ? NRF_FUEL_GAUGE_EXT_STATE_INFO_VBUS_CONNECTED : NRF_FUEL_GAUGE_EXT_STATE_INFO_VBUS_DISCONNECTED,
					      NULL);
	(void)nrf_fuel_gauge_ext_state_update(NRF_FUEL_GAUGE_EXT_STATE_INFO_CHARGE_STATE_CHANGE, &d);
}

int mf_fg_init(const mf_fg_sample_t *first, int charge_limit_ma)
{
	struct nrf_fuel_gauge_init_parameters p = {
		.v0 = (float)first->mv / 1000.0f,
		.i0 = -(float)first->ma_into_cell / 1000.0f,        /* the library: negative while charging */
		.t0 = (float)first->temp_dc / 10.0f,
		.model = &model,
	};
	int rc = nrf_fuel_gauge_init(&p, NULL);

	if (rc < 0) {
		LOG_WRN("fuel gauge init failed: %d", rc);
		running = false;
		return rc;
	}
	if (charge_limit_ma > 0) {
		union nrf_fuel_gauge_ext_state_info_data limit = {.charge_current_limit = (float)charge_limit_ma / 1000.0f};
		union nrf_fuel_gauge_ext_state_info_data term = {.charge_term_current = (float)charge_limit_ma / 10000.0f};

		(void)nrf_fuel_gauge_ext_state_update(NRF_FUEL_GAUGE_EXT_STATE_INFO_CHARGE_CURRENT_LIMIT, &limit);
		(void)nrf_fuel_gauge_ext_state_update(NRF_FUEL_GAUGE_EXT_STATE_INFO_TERM_CURRENT, &term);
	}
	inform(first);
	running = true;
	LOG_INF("fuel gauge %s, model %s", nrf_fuel_gauge_version, model.name);
	return 0;
}

int mf_fg_update(const mf_fg_sample_t *s, uint32_t dt_ms)
{
	float v = (float)s->mv / 1000.0f;
	float t = (float)s->temp_dc / 10.0f;
	float i;
	float soc;

	if (!running) {
		return -ENODEV;
	}
	inform(s);
	if (s->idle) {
		/* one reading of the processor awake says nothing about the hours between: feed the known average (discharge is positive for the library) */
		i = (float)MF_FG_IDLE_UA / 1000000.0f;
		nrf_fuel_gauge_idle_set(v, t, i);
	} else {
		i = -(float)s->ma_into_cell / 1000.0f;
	}
	soc = nrf_fuel_gauge_process(v, i, t, (float)dt_ms / 1000.0f, NULL);
	if (soc < 0.0f) {
		soc = 0.0f;
	}
	if (soc > 100.0f) {
		soc = 100.0f;
	}
	return (int)soc;
}

bool mf_fg_running(void)
{
	return running;
}
