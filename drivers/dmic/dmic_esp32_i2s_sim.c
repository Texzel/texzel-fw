/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * native_sim stand in for the ESP32-S3 I2S receiver (binding texzel,dmic-sim): the same core (request check, plan, conversion to PCM,
 * blocks for dmic_read), a timer where the DMA channel is, and recorded DMA buffers where the microphone is. The recording is what the
 * DMA buffer holds for the configuration: 16 bit samples for a PDM microphone (after the receiver's hardware filter), 32 bit words for an
 * I2S one. It plays in a loop, one buffer per period of the sample rate.
 */
#define DT_DRV_COMPAT texzel_dmic_sim

#include <errno.h>
#include <string.h>

#include "dmic_esp32_i2s_core.h"
#include "dmic_esp32_i2s_sim.h"

#define SIM_BUF_MAX ESP32_I2S_DMA_BUF_MAX

struct dmic_sim_data {
	struct esp32_dmic core;
	struct k_timer timer;
	const struct device *dev;
	const uint8_t *source;
	size_t source_len;
	size_t pos;
	uint8_t buf[SIM_BUF_MAX];
	uint32_t skip;                      /* DMA buffers still to be lost (an overrun injected by a test) */
	bool fail_start;                    /* the next start() fails (a test) */
};

static void tick(struct k_timer *timer)
{
	struct dmic_sim_data *data = CONTAINER_OF(timer, struct dmic_sim_data, timer);
	uint32_t n = data->core.plan.dma_bytes;

	if (data->skip > 0) {                /* the interrupt that never came: the microphone's samples for this period are gone */
		data->skip--;
		if (data->source_len) {
			data->pos = (data->pos + n) % data->source_len;
		}
		return;
	}
	for (uint32_t i = 0; i < n; i++) {
		if (data->source_len == 0) {
			data->buf[i] = 0;
		} else {
			data->buf[i] = data->source[data->pos];
			data->pos = (data->pos + 1) % data->source_len;
		}
	}
	esp32_dmic_raw(&data->core, data->buf);
}

static int prepare(const struct device *dev, const struct esp32_i2s_hw_cfg *hw, const struct esp32_i2s_hw_plan *plan)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(hw);
	return plan->dma_bytes <= SIM_BUF_MAX ? 0 : -ENOMEM;
}

static int start(const struct device *dev)
{
	struct dmic_sim_data *data = dev->data;
	const struct esp32_i2s_hw_cfg *hw = &data->core.cfg;

	if (data->fail_start) {              /* the clock or the DMA channel could not be had */
		data->fail_start = false;
		return -EIO;
	}
	uint32_t period_us = (uint32_t)(((uint64_t)hw->dma_frames * 1000000u) / hw->sample_rate_hz);

	data->pos = 0;
	data->skip = 0;
	k_timer_start(&data->timer, K_USEC(period_us), K_USEC(period_us));
	return 0;
}

static int stop(const struct device *dev)
{
	struct dmic_sim_data *data = dev->data;

	k_timer_stop(&data->timer);
	return 0;
}

static const struct esp32_dmic_backend backend = {
	.prepare = prepare,
	.start = start,
	.stop = stop,
};

void esp32_dmic_sim_source(const struct device *dev, const uint8_t *raw, size_t len)
{
	struct dmic_sim_data *data = dev->data;

	data->source = raw;
	data->source_len = len;
	data->pos = 0;
}

void esp32_dmic_sim_skip(const struct device *dev, uint32_t buffers)
{
	struct dmic_sim_data *data = dev->data;

	data->skip += buffers;
}

bool esp32_dmic_sim_pm_locked(const struct device *dev)
{
	struct dmic_sim_data *data = dev->data;

	return data->core.pm_locked;
}

void esp32_dmic_sim_fail_next_start(const struct device *dev)
{
	struct dmic_sim_data *data = dev->data;

	data->fail_start = true;
}

uint32_t esp32_dmic_sim_dropped(const struct device *dev)
{
	struct dmic_sim_data *data = dev->data;

	return data->core.dropped;
}

#define DMIC_SIM_INIT(inst)                                                                                                     \
	static const struct esp32_dmic_params params_##inst = ESP32_DMIC_PARAMS_DT_INST(inst);                                  \
	static void *queue_##inst[DT_INST_PROP(inst, queue_size)];                                                              \
	static struct dmic_sim_data data_##inst;                                                                                \
	static int init_##inst(const struct device *dev)                                                                        \
	{                                                                                                                       \
		data_##inst.dev = dev;                                                                                          \
		esp32_dmic_init(&data_##inst.core, &params_##inst, &backend, queue_##inst, DT_INST_PROP(inst, queue_size));     \
		k_timer_init(&data_##inst.timer, tick, NULL);                                                                   \
		return 0;                                                                                                       \
	}                                                                                                                       \
	DEVICE_DT_INST_DEFINE(inst, init_##inst, NULL, &data_##inst, NULL, POST_KERNEL, CONFIG_AUDIO_DMIC_INIT_PRIORITY,         \
			      &esp32_dmic_api);

DT_INST_FOREACH_STATUS_OKAY(DMIC_SIM_INIT)
