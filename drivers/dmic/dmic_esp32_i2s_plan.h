/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP32-S3 I2S receiver: what a configuration means. The clock the peripheral has to make, how big a DMA buffer is, how many bytes a
 * frame takes. Plain C with no header of Zephyr or of the HAL, so the register layer (dmic_esp32_i2s_hw.c), the driver and the
 * simulator all read it the same way, and a computer tests it.
 *
 * The numbers are ESP-IDF's (v5.1.6, components/driver/i2s: i2s_pdm_rx_calculate_clock, i2s_std_calculate_clock, i2s_get_buf_size).
 */
#ifndef DMIC_ESP32_I2S_PLAN_H_
#define DMIC_ESP32_I2S_PLAN_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The largest buffer one DMA descriptor can carry (ESP-IDF's I2S_DMA_BUFFER_MAX_SIZE) */
#define ESP32_I2S_DMA_BUF_MAX 4092u

enum esp32_i2s_hw_mode {
	ESP32_I2S_HW_PDM_RX,     /* a PDM microphone: the peripheral drives the clock and filters the bit stream down to 16 bit PCM */
	ESP32_I2S_HW_STD_RX,     /* an I2S microphone: the peripheral drives bclk and ws and receives 16 or 32 bit words */
};

enum esp32_i2s_hw_format {
	ESP32_I2S_FMT_PHILIPS,   /* data one bclk after the ws edge */
	ESP32_I2S_FMT_MSB,       /* left justified: data on the ws edge */
};

enum esp32_i2s_clk_src {
	ESP32_I2S_CLK_PLL_160M,  /* ESP-IDF's default (I2S_CLK_SRC_DEFAULT) */
	ESP32_I2S_CLK_XTAL,      /* the 40 MHz crystal: no PLL needed while the microphone runs */
};

struct esp32_i2s_hw_cfg {
	enum esp32_i2s_hw_mode mode;
	uint32_t sample_rate_hz;
	uint8_t data_bits;       /* PDM: 16. I2S: valid bits per sample in the DMA buffer, 16 or 32 */
	uint8_t slot_bits;       /* I2S: bits per slot on the wire, 16 or 32 (0: the same as data_bits). PDM: ignored */
	bool stereo;             /* both slots; otherwise one */
	bool right;              /* mono: the right slot (PDM: select pin high); otherwise the left */
	bool pdm_dsr_16;         /* PDM: down sampling by 16 (twice the PDM clock) instead of 8 */
	enum esp32_i2s_hw_format format;
	uint16_t mclk_multiple;  /* I2S: mclk = rate * multiple, 256 as in ESP-IDF's default */
	enum esp32_i2s_clk_src clk_src;
	uint32_t src_clk_hz;     /* the frequency of that clock: 160 MHz or 40 MHz */
	uint32_t dma_frames;     /* frames in one DMA buffer (ESP-IDF's dma_frame_num) */
};

struct esp32_i2s_hw_plan {
	struct {
		uint32_t sclk;           /* the clock the peripheral divides */
		uint32_t mclk;           /* the master clock it makes from it */
		uint32_t bclk;           /* the bit clock (for PDM: the clock on the microphone's pin) */
		uint16_t mclk_div;       /* sclk / mclk, the integer part */
		uint16_t bclk_div;       /* mclk / bclk */
	} clk;
	uint32_t dma_bytes;      /* one DMA buffer, as ESP-IDF's i2s_get_buf_size makes it */
	uint8_t active_slots;
	uint8_t bytes_per_sample;
};

/* The frequency of the PDM clock for a rate and a down sampling mode (the pin the microphone sees) */
uint32_t esp32_i2s_pdm_clk_hz(uint32_t sample_rate_hz, bool dsr_16);

/* The clock plan and the DMA buffer size for a configuration. No register is touched. 0, or -EINVAL when the rate does not fit. */
int esp32_i2s_hw_plan(const struct esp32_i2s_hw_cfg *cfg, struct esp32_i2s_hw_plan *plan);

/*
 * What the DMA buffer holds, as 16 bit PCM: 16 bit data is copied, 32 bit data keeps its top 16 bits (a 24 bit microphone puts its
 * sample in the top 24 bits of the word). `bytes` is a multiple of bytes_per_sample. Returns the number of samples written to `pcm`.
 */
uint32_t esp32_i2s_to_pcm16(const struct esp32_i2s_hw_plan *plan, const uint8_t *raw, uint32_t bytes, int16_t *pcm);

#ifdef __cplusplus
}
#endif

#endif /* DMIC_ESP32_I2S_PLAN_H_ */
