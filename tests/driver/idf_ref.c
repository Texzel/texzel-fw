/* ESP-IDF's I2S driver, run as a reference. See idf_ref.h. */
#include <string.h>

#include "idf_ref.h"
#include "register_log.h"

#include "driver/i2s_pdm.h"
#include "driver/i2s_std.h"
#include "i2s_private.h"

#define PIN_CLK I2S_GPIO_UNUSED     /* no pins: the pin matrix is not the registers, and the stubs have no matrix */
#define PIN_WS I2S_GPIO_UNUSED
#define PIN_DIN I2S_GPIO_UNUSED

static void run_pdm(i2s_chan_handle_t rx, const struct esp32_i2s_hw_cfg *cfg, struct run_result *out)
{
	i2s_slot_mode_t mode = cfg->stereo ? I2S_SLOT_MODE_STEREO : I2S_SLOT_MODE_MONO;
	i2s_pdm_rx_config_t pdm = {
		.clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(cfg->sample_rate_hz),
		.slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, mode),
		.gpio_cfg = {.clk = PIN_CLK, .din = PIN_DIN},
	};

	pdm.clk_cfg.clk_src = cfg->clk_src == ESP32_I2S_CLK_XTAL ? I2S_CLK_SRC_XTAL : I2S_CLK_SRC_PLL_160M;
	pdm.clk_cfg.dn_sample_mode = cfg->pdm_dsr_16 ? I2S_PDM_DSR_16S : I2S_PDM_DSR_8S;
	if (!cfg->stereo) {
		pdm.slot_cfg.slot_mask = cfg->right ? I2S_PDM_SLOT_RIGHT : I2S_PDM_SLOT_LEFT;
	}
	out->error = i2s_channel_init_pdm_rx_mode(rx, &pdm);
}

static void run_std(i2s_chan_handle_t rx, const struct esp32_i2s_hw_cfg *cfg, struct run_result *out)
{
	i2s_slot_mode_t mode = cfg->stereo ? I2S_SLOT_MODE_STEREO : I2S_SLOT_MODE_MONO;
	i2s_data_bit_width_t bits = (i2s_data_bit_width_t)cfg->data_bits;
	i2s_std_config_t std = {
		.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(cfg->sample_rate_hz),
		.slot_cfg = cfg->format == ESP32_I2S_FMT_PHILIPS ? (i2s_std_slot_config_t)I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(bits, mode)
								 : (i2s_std_slot_config_t)I2S_STD_MSB_SLOT_DEFAULT_CONFIG(bits, mode),
		.gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = PIN_CLK, .ws = PIN_WS, .dout = I2S_GPIO_UNUSED, .din = PIN_DIN},
	};
	uint32_t slot = cfg->slot_bits < cfg->data_bits ? cfg->data_bits : cfg->slot_bits;

	std.clk_cfg.clk_src = cfg->clk_src == ESP32_I2S_CLK_XTAL ? I2S_CLK_SRC_XTAL : I2S_CLK_SRC_PLL_160M;
	std.clk_cfg.mclk_multiple = (i2s_mclk_multiple_t)cfg->mclk_multiple;
	/* ESP-IDF's macros set the slot to "auto" and the ws width to the data width. A wider slot is the caller's to say, in both places. */
	std.slot_cfg.slot_bit_width = cfg->slot_bits == 0 ? I2S_SLOT_BIT_WIDTH_AUTO : (i2s_slot_bit_width_t)cfg->slot_bits;
	std.slot_cfg.ws_width = slot;
	if (!cfg->stereo) {
		std.slot_cfg.slot_mask = cfg->right ? I2S_STD_SLOT_RIGHT : I2S_STD_SLOT_LEFT;
	}
	out->error = i2s_channel_init_std_mode(rx, &std);
}

void idf_ref_run(const struct esp32_i2s_hw_cfg *cfg, struct run_result *out)
{
	i2s_chan_handle_t rx = NULL;
	i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);

	memset(out, 0, sizeof(*out));
	chan.dma_frame_num = cfg->dma_frames;
	out->error = i2s_new_channel(&chan, NULL, &rx);
	if (out->error != 0) {
		return;
	}
	reglog_mark(PHASE_ACQUIRED);

	if (cfg->mode == ESP32_I2S_HW_PDM_RX) {
		run_pdm(rx, cfg, out);
	} else {
		run_std(rx, cfg, out);
	}
	if (out->error != 0) {
		return;
	}
	out->dma_bytes = rx->dma.buf_size;
	reglog_mark(PHASE_CONFIGURED);

	i2s_channel_enable(rx);
	reglog_mark(PHASE_STARTED);
	i2s_channel_disable(rx);
	reglog_mark(PHASE_STOPPED);
	i2s_del_channel(rx);
	reglog_mark(PHASE_RELEASED);
}
