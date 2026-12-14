/* The configurations both sides are run for, and the run of our hardware layer. */
#ifndef CASES_H_
#define CASES_H_

#include <stddef.h>
#include <stdint.h>

#include "dmic_esp32_i2s_hw.h"

/* The phases of a run, as marker numbers in the register log. ESP-IDF's run (idf_ref.c) and ours (ours.c) make the same ones. */
enum {
	PHASE_ACQUIRED = 1,      /* the controller is taken and its clock enabled */
	PHASE_CONFIGURED,        /* slot, clock and mode are set */
	PHASE_STARTED,           /* the receiver runs */
	PHASE_STOPPED,
	PHASE_RELEASED,          /* the channel is deleted and the clock disabled */
};

struct run_result {
	uint32_t dma_bytes;      /* the size of one DMA buffer */
	int error;               /* the first error, 0 when none */
};

struct case_def {
	const char *name;        /* also the name of the recorded file (tests/fixtures/esp32_i2s/<name>.log) */
	struct esp32_i2s_hw_cfg cfg;
};

extern const struct case_def cases[];
extern const size_t case_count;

/* Run our hardware layer for a configuration, against the register log, in the same phases as ESP-IDF */
void ours_run(const struct esp32_i2s_hw_cfg *cfg, struct run_result *out);

#endif
