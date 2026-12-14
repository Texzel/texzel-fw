/* The clock plan and the DMA buffer size, as numbers worked out by hand from ESP-IDF's formulas (no registers involved). */
#include <errno.h>
#include <stdio.h>

#include "cases.h"

static int failures;

#define EXPECT(cond, what) \
	do { \
		if (!(cond)) { \
			printf("FAIL %s\n", what); \
			failures++; \
		} \
	} while (0)

static struct esp32_i2s_hw_cfg pdm(uint32_t rate, bool dsr16, uint32_t frames)
{
	struct esp32_i2s_hw_cfg c = {.mode = ESP32_I2S_HW_PDM_RX, .sample_rate_hz = rate, .data_bits = 16, .pdm_dsr_16 = dsr16,
				     .clk_src = ESP32_I2S_CLK_PLL_160M, .src_clk_hz = 160000000u, .dma_frames = frames};

	return c;
}

static struct esp32_i2s_hw_cfg std(uint32_t rate, uint8_t data, uint8_t slot, bool stereo, uint32_t frames)
{
	struct esp32_i2s_hw_cfg c = {.mode = ESP32_I2S_HW_STD_RX, .sample_rate_hz = rate, .data_bits = data, .slot_bits = slot, .stereo = stereo,
				     .mclk_multiple = 256, .clk_src = ESP32_I2S_CLK_PLL_160M, .src_clk_hz = 160000000u, .dma_frames = frames};

	return c;
}

int main(void)
{
	struct esp32_i2s_hw_plan p;
	struct esp32_i2s_hw_cfg c;

	/* PDM, 16 kHz, down sampling 8: the microphone's clock is 64 times the rate, bclk is divided by 8 from mclk */
	EXPECT(esp32_i2s_pdm_clk_hz(16000, false) == 1024000u, "pdm clock 16 kHz, 8 samples");
	EXPECT(esp32_i2s_pdm_clk_hz(16000, true) == 2048000u, "pdm clock 16 kHz, 16 samples");
	c = pdm(16000, false, 320);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == 0, "pdm 16 kHz plans");
	EXPECT(p.clk.bclk == 1024000u && p.clk.bclk_div == 8 && p.clk.mclk == 8192000u && p.clk.mclk_div == 19, "pdm 16 kHz clocks");
	EXPECT(p.dma_bytes == 640u && p.active_slots == 1 && p.bytes_per_sample == 2, "pdm 20 ms is 640 bytes");

	/* a rate the divider cannot reach: the source must be more than twice mclk */
	c = pdm(96000, true, 320);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == -EINVAL, "pdm 96 kHz with 16 samples is refused");
	c = pdm(48000, false, 320);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == 0, "pdm 48 kHz plans");
	c = pdm(16000, false, 0);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == -EINVAL, "no frames is refused");
	c = pdm(16000, false, 320);
	c.data_bits = 32;
	EXPECT(esp32_i2s_hw_plan(&c, &p) == -EINVAL, "pdm is 16 bit only");

	/* I2S, 16 kHz, 32 bit slots: bclk 64 times the rate, mclk 256 times, so bclk is mclk / 4 */
	c = std(16000, 32, 32, false, 320);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == 0, "i2s 16 kHz plans");
	EXPECT(p.clk.bclk == 1024000u && p.clk.mclk == 4096000u && p.clk.bclk_div == 4 && p.clk.mclk_div == 39, "i2s 16 kHz clocks");
	EXPECT(p.dma_bytes == 1280u && p.bytes_per_sample == 4 && p.active_slots == 1, "i2s 32 bit 20 ms is 1280 bytes");
	c = std(16000, 32, 32, true, 320);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == 0 && p.dma_bytes == 2560u && p.active_slots == 2, "i2s stereo doubles it");
	c = std(16000, 16, 32, false, 320);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == 0 && p.dma_bytes == 640u && p.clk.bclk == 1024000u, "16 bit data in a 32 bit slot: half the bytes, same wire");
	c = std(16000, 24, 32, false, 320);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == -EINVAL, "24 bit data is not offered (read 32 bit words)");

	/* the descriptor limit: 4092 bytes, in whole frames */
	c = std(48000, 32, 32, true, 600);            /* 4800 bytes asked for, frames of 8 bytes */
	EXPECT(esp32_i2s_hw_plan(&c, &p) == 0 && p.dma_bytes == 4088u, "a buffer over 4092 bytes is cut to whole frames");
	c = pdm(16000, false, 2100);
	EXPECT(esp32_i2s_hw_plan(&c, &p) == 0 && p.dma_bytes == 4092u, "a pdm buffer over 4092 bytes is cut to 4092");

	printf("%d failed\n", failures);
	return failures == 0 ? 0 : 1;
}
