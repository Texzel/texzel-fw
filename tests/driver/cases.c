/* The configurations the driver is checked for: the ones the Texzel boards use, and the ones next to them that exercise the other paths. */
#include "cases.h"

#define PLL_160M 160000000u
#define XTAL_40M 40000000u

/* A PDM microphone, mono: rate, down sampling by 16, right slot, clock source, its frequency, frames per DMA buffer */
#define PDM(rate_, dsr16_, right_, src_, srchz_, frames_) \
	{.mode = ESP32_I2S_HW_PDM_RX, .sample_rate_hz = (rate_), .data_bits = 16, .stereo = false, .right = (right_), .pdm_dsr_16 = (dsr16_), \
	 .clk_src = (src_), .src_clk_hz = (srchz_), .dma_frames = (frames_)}

/* An I2S microphone: rate, data bits, slot bits, stereo, right slot, format, clock source, its frequency, frames per DMA buffer */
#define STD(rate_, data_, slot_, stereo_, right_, fmt_, src_, srchz_, frames_) \
	{.mode = ESP32_I2S_HW_STD_RX, .sample_rate_hz = (rate_), .data_bits = (data_), .slot_bits = (slot_), .stereo = (stereo_), \
	 .right = (right_), .format = (fmt_), .mclk_multiple = 256, .clk_src = (src_), .src_clk_hz = (srchz_), .dma_frames = (frames_)}

const struct case_def cases[] = {
	/* the PDM board: 16 kHz, 20 ms blocks (320 frames), the PLL, as ESP-IDF's default */
	{"pdm_16k_mono_left", PDM(16000, false, false, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"pdm_16k_mono_right", PDM(16000, false, true, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"pdm_16k_dsr16", PDM(16000, true, false, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"pdm_16k_xtal", PDM(16000, false, false, ESP32_I2S_CLK_XTAL, XTAL_40M, 320)},
	{"pdm_8k_mono_left", PDM(8000, false, false, ESP32_I2S_CLK_PLL_160M, PLL_160M, 160)},
	{"pdm_16k_long_blocks", PDM(16000, false, false, ESP32_I2S_CLK_PLL_160M, PLL_160M, 2100)},   /* 131 ms: 4200 bytes, cut to the 4092 limit */
	{"pdm_16k_stereo", {.mode = ESP32_I2S_HW_PDM_RX, .sample_rate_hz = 16000, .data_bits = 16, .stereo = true,
			    .clk_src = ESP32_I2S_CLK_PLL_160M, .src_clk_hz = PLL_160M, .dma_frames = 320}},
	/* the I2S board: a 24 bit microphone in a 32 bit slot, read as 32 bit words (software takes the top 16) or as 16 bit */
	{"std_16k_32in32_left", STD(16000, 32, 32, false, false, ESP32_I2S_FMT_PHILIPS, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"std_16k_32in32_right", STD(16000, 32, 32, false, true, ESP32_I2S_FMT_PHILIPS, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"std_16k_16in32_left", STD(16000, 16, 32, false, false, ESP32_I2S_FMT_PHILIPS, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"std_16k_16in16_left", STD(16000, 16, 16, false, false, ESP32_I2S_FMT_PHILIPS, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"std_16k_32in32_msb", STD(16000, 32, 32, false, false, ESP32_I2S_FMT_MSB, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"std_16k_32in32_stereo", STD(16000, 32, 32, true, false, ESP32_I2S_FMT_PHILIPS, ESP32_I2S_CLK_PLL_160M, PLL_160M, 320)},
	{"std_16k_32in32_xtal", STD(16000, 32, 32, false, false, ESP32_I2S_FMT_PHILIPS, ESP32_I2S_CLK_XTAL, XTAL_40M, 320)},
	{"std_48k_32in32_left", STD(48000, 32, 32, false, false, ESP32_I2S_FMT_PHILIPS, ESP32_I2S_CLK_PLL_160M, PLL_160M, 960)},
};

const size_t case_count = sizeof(cases) / sizeof(cases[0]);
