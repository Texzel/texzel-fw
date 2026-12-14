/* Our hardware layer, driven in the phases the Zephyr driver drives it (dmic_esp32_i2s.c): take, configure, start, stop, give back. */
#include <string.h>

#include "cases.h"
#include "register_log.h"

void ours_run(const struct esp32_i2s_hw_cfg *cfg, struct run_result *out)
{
	i2s_hal_context_t hal;
	struct esp32_i2s_hw_plan plan;

	memset(out, 0, sizeof(*out));
	i2s_hal_init(&hal, 0);

	esp32_i2s_hw_acquire(&hal);
	reglog_mark(PHASE_ACQUIRED);

	out->error = esp32_i2s_hw_plan(cfg, &plan);
	if (out->error != 0) {
		return;
	}
	out->dma_bytes = plan.dma_bytes;
	esp32_i2s_hw_configure(&hal, cfg, &plan);
	reglog_mark(PHASE_CONFIGURED);

	esp32_i2s_hw_rx_prepare(&hal);
	esp32_i2s_hw_rx_run(&hal);
	reglog_mark(PHASE_STARTED);

	esp32_i2s_hw_rx_halt(&hal);
	reglog_mark(PHASE_STOPPED);

	esp32_i2s_hw_release(&hal);
	reglog_mark(PHASE_RELEASED);
}
