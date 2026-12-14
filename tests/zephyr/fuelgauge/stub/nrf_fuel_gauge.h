/*
 * A stand in for the parts of Nordic's nRF Fuel Gauge API that ports/zephyr/mf_fuel_gauge.c calls. Written for this test from the
 * calls the wrapper makes: it holds no Nordic code, header text or data, and the test links no Nordic library. The names are the API's so
 * the wrapper compiles unchanged; the behaviour is a recorder (stub.c) that the tests read.
 */
#ifndef STUB_NRF_FUEL_GAUGE_H
#define STUB_NRF_FUEL_GAUGE_H

struct battery_model {
	const char *name;
};

struct nrf_fuel_gauge_init_parameters {
	float v0, i0, t0;
	const struct battery_model *model;
};

enum nrf_fuel_gauge_charge_state {
	NRF_FUEL_GAUGE_CHARGE_STATE_IDLE,
	NRF_FUEL_GAUGE_CHARGE_STATE_TRICKLE,
	NRF_FUEL_GAUGE_CHARGE_STATE_CC,
	NRF_FUEL_GAUGE_CHARGE_STATE_CV,
	NRF_FUEL_GAUGE_CHARGE_STATE_COMPLETE,
};

enum nrf_fuel_gauge_ext_state_info_type {
	NRF_FUEL_GAUGE_EXT_STATE_INFO_VBUS_CONNECTED,
	NRF_FUEL_GAUGE_EXT_STATE_INFO_VBUS_DISCONNECTED,
	NRF_FUEL_GAUGE_EXT_STATE_INFO_CHARGE_STATE_CHANGE,
	NRF_FUEL_GAUGE_EXT_STATE_INFO_CHARGE_CURRENT_LIMIT,
	NRF_FUEL_GAUGE_EXT_STATE_INFO_TERM_CURRENT,
};

union nrf_fuel_gauge_ext_state_info_data {
	enum nrf_fuel_gauge_charge_state charge_state;
	float charge_current_limit;
	float charge_term_current;
};

extern const char nrf_fuel_gauge_version[];

int nrf_fuel_gauge_init(const struct nrf_fuel_gauge_init_parameters *p, float *v_delta);
int nrf_fuel_gauge_ext_state_update(enum nrf_fuel_gauge_ext_state_info_type t, const union nrf_fuel_gauge_ext_state_info_data *d);
int nrf_fuel_gauge_idle_set(float v, float t, float i);
float nrf_fuel_gauge_process(float v, float i, float t, float dt, void *vp);

#endif
