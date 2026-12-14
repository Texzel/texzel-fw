/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * DMIC API on top of a raw sample source: what both the ESP32-S3 driver (dmic_esp32_i2s.c, the I2S controller and a GDMA channel) and
 * the native_sim stand in (dmic_esp32_i2s_sim.c, recorded data) share. The core checks the request, makes the plan
 * (dmic_esp32_i2s_plan.h), turns each raw DMA buffer into one block of 16 bit PCM in the application's memory slab and queues it for
 * dmic_read(). A backend only starts and stops the raw data and hands every finished buffer to esp32_dmic_raw().
 */
#ifndef DMIC_ESP32_I2S_CORE_H_
#define DMIC_ESP32_I2S_CORE_H_

#include <zephyr/audio/dmic.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>

#include "dmic_esp32_i2s_plan.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What devicetree fixes about a board's microphone */
struct esp32_dmic_params {
	enum esp32_i2s_hw_mode mode;
	uint8_t data_bits;                 /* I2S: 16 or 32 (what the DMA buffer holds). PDM: 16 */
	uint8_t slot_bits;                 /* I2S: bits per slot on the wire */
	bool right;                        /* the slot the microphone is wired to */
	bool pdm_dsr_16;
	enum esp32_i2s_hw_format format;
	enum esp32_i2s_clk_src clk_src;
	uint32_t src_clk_hz;
};

/* The parameters of a devicetree instance (the properties of texzel,dmic-common.yaml). The clock sources are those of the ESP32-S3. */
#define ESP32_DMIC_PARAMS_DT_INST(inst)                                                                                         \
	{                                                                                                                       \
		.mode = DT_INST_ENUM_IDX(inst, mode) == 0 ? ESP32_I2S_HW_PDM_RX : ESP32_I2S_HW_STD_RX,                         \
		.data_bits = DT_INST_ENUM_IDX(inst, mode) == 0 ? 16 : DT_INST_PROP(inst, data_bits),                            \
		.slot_bits = DT_INST_PROP(inst, slot_bits),                                                                     \
		.right = DT_INST_ENUM_IDX(inst, mic_slot) == 1,                                                                 \
		.pdm_dsr_16 = DT_INST_PROP(inst, pdm_downsample) == 16,                                                         \
		.format = DT_INST_ENUM_IDX(inst, i2s_format) == 0 ? ESP32_I2S_FMT_PHILIPS : ESP32_I2S_FMT_MSB,                  \
		.clk_src = DT_INST_ENUM_IDX(inst, clock_source) == 0 ? ESP32_I2S_CLK_PLL_160M : ESP32_I2S_CLK_XTAL,            \
		.src_clk_hz = DT_INST_ENUM_IDX(inst, clock_source) == 0 ? 160000000u : 40000000u,                               \
	}

struct esp32_dmic;

/* What a backend does. All of them are called with the core's configuration in place. */
struct esp32_dmic_backend {
	/* Make the receiver ready for this plan (check what the hardware can do). Called by dmic_configure(). */
	int (*prepare)(const struct device *dev, const struct esp32_i2s_hw_cfg *cfg, const struct esp32_i2s_hw_plan *plan);
	/* Start delivering raw buffers of plan->dma_bytes, one esp32_dmic_raw() call each. Called by DMIC_TRIGGER_START. */
	int (*start)(const struct device *dev);
	/* Stop, and give the clock and the DMA channel back. Called by DMIC_TRIGGER_STOP. */
	int (*stop)(const struct device *dev);
};

struct esp32_dmic {
	const struct esp32_dmic_params *params;
	const struct esp32_dmic_backend *backend;
	struct k_msgq queue;                      /* finished blocks (pointers into the slab) */
	void **queue_storage;
	uint32_t queue_len;
	struct k_mem_slab *slab;
	struct esp32_i2s_hw_cfg cfg;
	struct esp32_i2s_hw_plan plan;
	size_t block_size;                        /* bytes of PCM in one block, as the application asked */
	bool configured;
	bool running;
	bool pm_locked;                           /* the light sleep lock is held: a run is going */
	uint32_t dropped;                        /* raw buffers lost for want of a slab block or queue room */
	uint32_t delivered;
};

/* The DMIC API of a device whose data is a struct esp32_dmic */
extern const struct _dmic_ops esp32_dmic_api;

void esp32_dmic_init(struct esp32_dmic *d, const struct esp32_dmic_params *params, const struct esp32_dmic_backend *backend,
		     void **queue_storage, uint32_t queue_len);

/* A finished raw DMA buffer of plan.dma_bytes. Safe from an interrupt. Does nothing when no block is free (the buffer is counted as dropped). */
void esp32_dmic_raw(struct esp32_dmic *d, const uint8_t *raw);

#ifdef __cplusplus
}
#endif

#endif /* DMIC_ESP32_I2S_CORE_H_ */
