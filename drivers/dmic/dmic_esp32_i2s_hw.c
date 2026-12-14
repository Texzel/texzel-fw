/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP32-S3 I2S receiver, register level. See dmic_esp32_i2s_hw.h.
 */
#include "dmic_esp32_i2s_hw.h"

static i2s_clock_src_t hal_clk_src(enum esp32_i2s_clk_src src)
{
	return src == ESP32_I2S_CLK_XTAL ? I2S_CLK_SRC_XTAL : I2S_CLK_SRC_PLL_160M;
}

static i2s_hal_clock_info_t hal_clk_info(const struct esp32_i2s_hw_plan *plan)
{
	i2s_hal_clock_info_t info = {
		.sclk = plan->clk.sclk,
		.mclk = plan->clk.mclk,
		.bclk = plan->clk.bclk,
		.mclk_div = plan->clk.mclk_div,
		.bclk_div = plan->clk.bclk_div,
	};

	return info;
}

static uint8_t slot_bits(const struct esp32_i2s_hw_cfg *cfg)
{
	return cfg->slot_bits < cfg->data_bits ? cfg->data_bits : cfg->slot_bits;
}

void esp32_i2s_hw_acquire(i2s_hal_context_t *hal)
{
	i2s_ll_enable_clock(hal->dev);
}

void esp32_i2s_hw_release(i2s_hal_context_t *hal)
{
	i2s_ll_rx_disable_clock(hal->dev);
	i2s_ll_disable_clock(hal->dev);
}

void esp32_i2s_hw_set_eof(i2s_hal_context_t *hal, uint32_t bytes)
{
	i2s_ll_rx_set_eof_num(hal->dev, bytes);
}

static void configure_pdm(i2s_hal_context_t *hal, const struct esp32_i2s_hw_cfg *cfg, const struct esp32_i2s_hw_plan *plan)
{
	i2s_hal_clock_info_t clk = hal_clk_info(plan);
	i2s_hal_slot_config_t slot = {
		.data_bit_width = I2S_DATA_BIT_WIDTH_16BIT,
		.slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
		.slot_mode = cfg->stereo ? I2S_SLOT_MODE_STEREO : I2S_SLOT_MODE_MONO,
	};

	slot.pdm_rx.slot_mask = cfg->stereo ? I2S_PDM_SLOT_BOTH : (cfg->right ? I2S_PDM_SLOT_RIGHT : I2S_PDM_SLOT_LEFT);

	/* i2s_pdm_rx_set_slot: the DMA buffer size reaches the receiver as its end of frame count, then the slot */
	esp32_i2s_hw_set_eof(hal, plan->dma_bytes);
	i2s_ll_share_bck_ws(hal->dev, false);
	i2s_hal_pdm_set_rx_slot(hal, false, &slot);
	/* i2s_pdm_rx_set_gpio: the register side of it */
	i2s_ll_mclk_bind_to_rx_clk(hal->dev);
	/* i2s_pdm_rx_set_clock */
	i2s_ll_rx_set_pdm_dsr(hal->dev, cfg->pdm_dsr_16 ? I2S_PDM_DSR_16S : I2S_PDM_DSR_8S);
	i2s_hal_set_rx_clock(hal, &clk, hal_clk_src(cfg->clk_src));
	/* i2s_channel_init_pdm_rx_mode, after the DMA interrupt is set up */
	i2s_ll_rx_enable_pdm(hal->dev);
	i2s_ll_rx_enable_clock(hal->dev);
}

static void configure_std(i2s_hal_context_t *hal, const struct esp32_i2s_hw_cfg *cfg, const struct esp32_i2s_hw_plan *plan)
{
	bool philips = cfg->format == ESP32_I2S_FMT_PHILIPS;
	i2s_hal_clock_info_t clk = hal_clk_info(plan);
	i2s_hal_slot_config_t slot = {
		.data_bit_width = (i2s_data_bit_width_t)cfg->data_bits,
		.slot_bit_width = cfg->slot_bits == 0 ? I2S_SLOT_BIT_WIDTH_AUTO : (i2s_slot_bit_width_t)cfg->slot_bits,
		.slot_mode = cfg->stereo ? I2S_SLOT_MODE_STEREO : I2S_SLOT_MODE_MONO,
	};

	/* I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG and I2S_STD_MSB_SLOT_DEFAULT_CONFIG, with the slot the board's microphone is wired to */
	slot.std.slot_mask = cfg->stereo ? I2S_STD_SLOT_BOTH : (cfg->right ? I2S_STD_SLOT_RIGHT : I2S_STD_SLOT_LEFT);
	slot.std.ws_width = slot_bits(cfg);
	slot.std.ws_pol = false;
	slot.std.bit_shift = philips;
	slot.std.left_align = true;
	slot.std.big_endian = false;
	slot.std.bit_order_lsb = false;

	/* i2s_std_set_gpio, master, receive only: the register side of it */
	i2s_ll_mclk_bind_to_rx_clk(hal->dev);
	/* i2s_std_set_slot */
	esp32_i2s_hw_set_eof(hal, plan->dma_bytes);
	i2s_ll_share_bck_ws(hal->dev, false);
	i2s_hal_std_set_rx_slot(hal, false, &slot);
	/* i2s_std_set_clock */
	i2s_hal_set_rx_clock(hal, &clk, hal_clk_src(cfg->clk_src));
	/* i2s_channel_init_std_mode, after the DMA interrupt is set up */
	i2s_ll_rx_enable_std(hal->dev);
	i2s_ll_rx_enable_clock(hal->dev);
}

void esp32_i2s_hw_configure(i2s_hal_context_t *hal, const struct esp32_i2s_hw_cfg *cfg, const struct esp32_i2s_hw_plan *plan)
{
	if (cfg->mode == ESP32_I2S_HW_PDM_RX) {
		configure_pdm(hal, cfg, plan);
	} else {
		configure_std(hal, cfg, plan);
	}
}

void esp32_i2s_hw_rx_prepare(i2s_hal_context_t *hal)
{
	/* i2s_rx_channel_start: reset, reset the DMA channel (the Zephyr DMA driver does that), reset the FIFO */
	i2s_hal_rx_reset(hal);
	i2s_hal_rx_reset_fifo(hal);
}

void esp32_i2s_hw_rx_run(i2s_hal_context_t *hal)
{
	i2s_hal_rx_start(hal);
}

void esp32_i2s_hw_rx_halt(i2s_hal_context_t *hal)
{
	i2s_hal_rx_stop(hal);
}
