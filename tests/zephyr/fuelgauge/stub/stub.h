/* What the stand in library recorded, and what the test makes it answer. */
#ifndef STUB_H
#define STUB_H

#include "nrf_fuel_gauge.h"

#define STUB_MAX_EXT 16

struct stub_state {
	int init_rc;                       /* what nrf_fuel_gauge_init returns */
	float soc;                         /* what nrf_fuel_gauge_process returns */
	int init_calls, process_calls, idle_calls;
	struct nrf_fuel_gauge_init_parameters init;
	const char *model_name;
	float proc_v, proc_i, proc_t, proc_dt;
	float idle_v, idle_t, idle_i;
	int n_ext;
	enum nrf_fuel_gauge_ext_state_info_type ext_type[STUB_MAX_EXT];
	union nrf_fuel_gauge_ext_state_info_data ext_data[STUB_MAX_EXT];
};

extern struct stub_state stub;
void stub_reset(void);

#endif
