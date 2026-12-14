/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * DMIC driver for the ESP32-S3 I2S controller, receive only. Binding: dts/bindings/audio/texzel,esp32-i2s-dmic.yaml.
 *
 * Layers (see drivers/dmic/README.md):
 *   dmic_esp32_i2s_core.c   the DMIC API, the request check, the blocks of PCM for the application
 *   dmic_esp32_i2s_plan.c   clocks and DMA buffer size (ESP-IDF's formulas)
 *   dmic_esp32_i2s_hw.c     the register writes, in ESP-IDF's order (tests/driver compares them with ESP-IDF's own)
 *   this file               the clock gate, the pins, the GDMA channel and the glue
 *
 * The receiver is powered only while the microphone runs: START opens the peripheral clock and programs every register, STOP closes the
 * clock again (the peripheral resets when its clock is gated, so nothing is kept between runs).
 *
 * The GDMA of Zephyr has no ring of descriptors, so two buffers take turns: the channel is reloaded with the other one as the first thing
 * the interrupt does, and the finished one is converted after that. Samples that arrive in the few microseconds between the end of one
 * buffer and the restart stay in the receiver's FIFO; if the interrupt is ever later than the FIFO is deep, samples are lost (the
 * overrun is not counted by hardware here; the block counter `dropped` counts only blocks the application did not collect).
 */
#define DT_DRV_COMPAT texzel_esp32_i2s_dmic

#include <errno.h>

#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/dma.h>
#include <zephyr/drivers/dma/dma_esp32.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/logging/log.h>

#include <hal/i2s_hal.h>

#include "dmic_esp32_i2s_core.h"
#include "dmic_esp32_i2s_hw.h"

LOG_MODULE_DECLARE(dmic_esp32_i2s, CONFIG_AUDIO_DMIC_LOG_LEVEL);

#define BUF_BYTES CONFIG_DMIC_ESP32_I2S_DMA_BUFFER_BYTES

struct dmic_esp32_config {
	i2s_hal_context_t hal;
	int unit;
	const struct pinctrl_dev_config *pcfg;
	const struct device *clock_dev;
	clock_control_subsys_t clock_subsys;
	const struct device *dma_dev;
	uint32_t dma_channel;
};

struct dmic_esp32_data {
	struct esp32_dmic core;           /* first: the core's functions get the same pointer */
	uint8_t buf[2][BUF_BYTES] __aligned(4);
	uint8_t active;                   /* the buffer the DMA channel is filling */
	struct esp32_i2s_hw_plan plan;
	struct esp32_i2s_hw_cfg hw;
};

static void dma_done(const struct device *dma, void *user_data, uint32_t channel, int status)
{
	const struct device *dev = user_data;
	const struct dmic_esp32_config *cfg = dev->config;
	struct dmic_esp32_data *data = dev->data;
	i2s_hal_context_t *hal = (i2s_hal_context_t *)&cfg->hal;
	uint8_t done = data->active;

	if (!data->core.running || status < 0) {
		if (status < 0) {
			data->core.dropped++;
		}
		return;
	}
	/* The other buffer first: the receiver is still running and every microsecond here is a sample in the FIFO */
	data->active = done ^ 1u;
	if (dma_reload(dma, cfg->dma_channel, 0, (uint32_t)data->buf[data->active], data->plan.dma_bytes) == 0) {
		esp32_i2s_hw_set_eof(hal, data->plan.dma_bytes);
		(void)dma_start(dma, cfg->dma_channel);
	}
	esp32_dmic_raw(&data->core, data->buf[done]);
}

static int prepare(const struct device *dev, const struct esp32_i2s_hw_cfg *hw, const struct esp32_i2s_hw_plan *plan)
{
	struct dmic_esp32_data *data = dev->data;

	if (plan->dma_bytes > BUF_BYTES) {
		LOG_ERR("a block needs %u bytes of DMA buffer, CONFIG_DMIC_ESP32_I2S_DMA_BUFFER_BYTES is %d", (unsigned int)plan->dma_bytes,
			BUF_BYTES);
		return -ENOMEM;
	}
	data->hw = *hw;
	data->plan = *plan;
	return 0;
}

static int start(const struct device *dev)
{
	const struct dmic_esp32_config *cfg = dev->config;
	struct dmic_esp32_data *data = dev->data;
	i2s_hal_context_t *hal = (i2s_hal_context_t *)&cfg->hal;
	struct dma_block_config blk = {
		.dest_address = (uint32_t)data->buf[0],
		.block_size = data->plan.dma_bytes,
	};
	struct dma_config dma = {
		.channel_direction = PERIPHERAL_TO_MEMORY,
		.dma_callback = dma_done,
		.user_data = (void *)dev,
		.dma_slot = cfg->unit == 0 ? ESP_GDMA_TRIG_PERIPH_I2S0 : ESP_GDMA_TRIG_PERIPH_I2S1,
		.block_count = 1,
		.head_block = &blk,
	};
	int rc;

	rc = clock_control_on(cfg->clock_dev, cfg->clock_subsys);
	if (rc != 0) {
		return rc;
	}
	data->active = 0;
	esp32_i2s_hw_acquire(hal);
	esp32_i2s_hw_configure(hal, &data->hw, &data->plan);
	esp32_i2s_hw_rx_prepare(hal);
	rc = dma_config(cfg->dma_dev, cfg->dma_channel, &dma);
	if (rc == 0) {
		rc = dma_start(cfg->dma_dev, cfg->dma_channel);
	}
	if (rc != 0) {
		esp32_i2s_hw_release(hal);
		(void)clock_control_off(cfg->clock_dev, cfg->clock_subsys);
		return rc;
	}
	esp32_i2s_hw_rx_run(hal);
	return 0;
}

static int stop(const struct device *dev)
{
	const struct dmic_esp32_config *cfg = dev->config;
	i2s_hal_context_t *hal = (i2s_hal_context_t *)&cfg->hal;

	esp32_i2s_hw_rx_halt(hal);
	(void)dma_stop(cfg->dma_dev, cfg->dma_channel);
	esp32_i2s_hw_release(hal);
	return clock_control_off(cfg->clock_dev, cfg->clock_subsys);
}

static const struct esp32_dmic_backend backend = {
	.prepare = prepare,
	.start = start,
	.stop = stop,
};

static int dmic_esp32_init(const struct device *dev)
{
	const struct dmic_esp32_config *cfg = dev->config;

	if (!device_is_ready(cfg->clock_dev) || !device_is_ready(cfg->dma_dev)) {
		return -ENODEV;
	}
	return pinctrl_apply_state(cfg->pcfg, PINCTRL_STATE_DEFAULT);
}

#define DMIC_ESP32_INIT(inst)                                                                                                   \
	PINCTRL_DT_INST_DEFINE(inst);                                                                                           \
	static const struct esp32_dmic_params params_##inst = ESP32_DMIC_PARAMS_DT_INST(inst);                                  \
	static void *queue_##inst[DT_INST_PROP(inst, queue_size)];                                                              \
	static struct dmic_esp32_data data_##inst;                                                                              \
	static const struct dmic_esp32_config config_##inst = {                                                                 \
		.hal = {.dev = (i2s_dev_t *)DT_INST_REG_ADDR(inst)},                                                            \
		.unit = DT_INST_PROP(inst, unit),                                                                               \
		.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(inst),                                                                   \
		.clock_dev = DEVICE_DT_GET(DT_INST_CLOCKS_CTLR(inst)),                                                          \
		.clock_subsys = (clock_control_subsys_t)DT_INST_CLOCKS_CELL(inst, offset),                                      \
		.dma_dev = DEVICE_DT_GET(DT_INST_DMAS_CTLR_BY_NAME(inst, rx)),                                                  \
		.dma_channel = DT_INST_DMAS_CELL_BY_NAME(inst, rx, channel),                                                    \
	};                                                                                                                      \
	static int init_##inst(const struct device *dev)                                                                        \
	{                                                                                                                       \
		esp32_dmic_init(&data_##inst.core, &params_##inst, &backend, queue_##inst, DT_INST_PROP(inst, queue_size));     \
		return dmic_esp32_init(dev);                                                                                    \
	}                                                                                                                       \
	DEVICE_DT_INST_DEFINE(inst, init_##inst, NULL, &data_##inst, &config_##inst, POST_KERNEL, CONFIG_AUDIO_DMIC_INIT_PRIORITY, \
			      &esp32_dmic_api);

DT_INST_FOREACH_STATUS_OKAY(DMIC_ESP32_INIT)
