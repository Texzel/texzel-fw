/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP32-S3 I2S receiver: what a configuration means. See dmic_esp32_i2s_plan.h.
 */
#include <errno.h>
#include <string.h>

#include "dmic_esp32_i2s_plan.h"

#define PDM_BCK_FACTOR 64u      /* I2S_LL_PDM_BCK_FACTOR */
#define PDM_BCLK_DIV 8u         /* i2s_pdm_rx_calculate_clock fixes bclk_div at 8 */

uint32_t esp32_i2s_pdm_clk_hz(uint32_t sample_rate_hz, bool dsr_16)
{
	return sample_rate_hz * PDM_BCK_FACTOR * (dsr_16 ? 2u : 1u);
}

static uint8_t slot_bits(const struct esp32_i2s_hw_cfg *cfg)
{
	/* i2s_std_calculate_clock: the slot is the wider of the slot width and the data width; "auto" is the data width */
	return cfg->slot_bits < cfg->data_bits ? cfg->data_bits : cfg->slot_bits;
}

/* i2s_get_buf_size (the non ESP32 branch): bytes per sample from the data width, active slots from the slot mode, 4092 bytes at most */
static uint32_t dma_buf_size(uint32_t data_bits, uint32_t active_slots, uint32_t frames)
{
	uint32_t bytes_per_sample = (data_bits + 7u) / 8u;
	uint32_t bytes_per_frame = bytes_per_sample * active_slots;
	uint32_t size = frames * bytes_per_frame;

	if (size > ESP32_I2S_DMA_BUF_MAX) {
		size = (ESP32_I2S_DMA_BUF_MAX / bytes_per_frame) * bytes_per_frame;
	}
	return size;
}

int esp32_i2s_hw_plan(const struct esp32_i2s_hw_cfg *cfg, struct esp32_i2s_hw_plan *plan)
{
	uint32_t bclk, mclk, bclk_div;

	if (cfg->sample_rate_hz == 0 || cfg->src_clk_hz == 0 || cfg->dma_frames == 0) {
		return -EINVAL;
	}
	if (cfg->mode == ESP32_I2S_HW_PDM_RX) {
		if (cfg->data_bits != 16) {
			return -EINVAL;      /* the PDM filter delivers 16 bit samples only */
		}
		/* i2s_pdm_rx_calculate_clock */
		bclk = esp32_i2s_pdm_clk_hz(cfg->sample_rate_hz, cfg->pdm_dsr_16);
		bclk_div = PDM_BCLK_DIV;
		mclk = bclk * bclk_div;
	} else {
		if (cfg->data_bits != 16 && cfg->data_bits != 32) {
			return -EINVAL;
		}
		/* i2s_std_calculate_clock, master role, two slots in the frame whether one or both are read */
		bclk = cfg->sample_rate_hz * 2u * slot_bits(cfg);
		mclk = cfg->sample_rate_hz * cfg->mclk_multiple;
		bclk_div = mclk / bclk;
		if (bclk_div == 0) {
			return -EINVAL;
		}
	}
	/* "use float for check in case the mclk division might be carried up in the fine division calculation" */
	if (!(cfg->src_clk_hz / (float)mclk > 1.99f)) {
		return -EINVAL;
	}
	plan->clk.sclk = cfg->src_clk_hz;
	plan->clk.mclk = mclk;
	plan->clk.bclk = bclk;
	plan->clk.bclk_div = (uint16_t)bclk_div;
	plan->clk.mclk_div = (uint16_t)(cfg->src_clk_hz / mclk);
	plan->active_slots = cfg->stereo ? 2 : 1;
	plan->bytes_per_sample = (cfg->data_bits + 7u) / 8u;
	plan->dma_bytes = dma_buf_size(cfg->data_bits, plan->active_slots, cfg->dma_frames);
	return 0;
}

uint32_t esp32_i2s_to_pcm16(const struct esp32_i2s_hw_plan *plan, const uint8_t *raw, uint32_t bytes, int16_t *pcm)
{
	uint32_t n = bytes / plan->bytes_per_sample;

	if (plan->bytes_per_sample == 2) {
		memcpy(pcm, raw, n * 2u);
	} else {
		for (uint32_t i = 0; i < n; i++) {
			int32_t word;

			memcpy(&word, raw + i * 4u, 4);
			pcm[i] = (int16_t)(word >> 16);
		}
	}
	return n;
}
