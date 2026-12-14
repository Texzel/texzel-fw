#include <string.h>

#include "stub.h"

const char nrf_fuel_gauge_version[] = "stub";
struct stub_state stub;

void stub_reset(void)
{
	memset(&stub, 0, sizeof(stub));
	stub.soc = 50.0f;
}

int nrf_fuel_gauge_init(const struct nrf_fuel_gauge_init_parameters *p, float *v_delta)
{
	(void)v_delta;
	stub.init_calls++;
	stub.init = *p;
	stub.model_name = p->model ? p->model->name : NULL;
	return stub.init_rc;
}

int nrf_fuel_gauge_ext_state_update(enum nrf_fuel_gauge_ext_state_info_type t, const union nrf_fuel_gauge_ext_state_info_data *d)
{
	if (stub.n_ext < STUB_MAX_EXT) {
		stub.ext_type[stub.n_ext] = t;
		if (d) {
			stub.ext_data[stub.n_ext] = *d;
		}
		stub.n_ext++;
	}
	return 0;
}

int nrf_fuel_gauge_idle_set(float v, float t, float i)
{
	stub.idle_calls++;
	stub.idle_v = v;
	stub.idle_t = t;
	stub.idle_i = i;
	return 0;
}

float nrf_fuel_gauge_process(float v, float i, float t, float dt, void *vp)
{
	(void)vp;
	stub.process_calls++;
	stub.proc_v = v;
	stub.proc_i = i;
	stub.proc_t = t;
	stub.proc_dt = dt;
	return stub.soc;
}
