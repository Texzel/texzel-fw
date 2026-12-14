/*
 * The cue tones of the DK2 (core/mf_cue.h): the 8 ohm speaker on the Adafruit 5769 Audio BFF, driven by the MAX98357A amplifier on I2S0.
 *
 * The recorder asks for a cue with mf_port_tone_play(); a thread of its own plays the beeps of the cue's table row, so the recorder never waits for the speaker. Each beep is
 * a sine of the row's frequency, with a short ramp at both ends so it does not click. A pause is silence of the row's length. The amplifier takes stereo and mixes it, so both
 * channels carry the same samples. The pins are in the board overlay (boards/xiao_sense/mf.overlay: D1 data, D2 word clock, D3 bit clock), copied from the current firmware.
 *
 * The microphone hears the speaker. The recorder marks each cue's time in the segment it is writing (cue_marks), and the server cuts them out before ASR.
 *
 * Unmeasured on a board: the loudness, that the amplifier's pop at start is acceptable, and the current while idle.
 */
#include <errno.h>
#include <math.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "mf_cue.h"
#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_tone, LOG_LEVEL_INF);

#define RATE 16000
#define CHANNELS 2
#define BLOCK_MS 10
#define FRAMES (RATE * BLOCK_MS / 1000)
#define BLOCK_BYTES (FRAMES * CHANNELS * sizeof(int16_t))
#define SLAB_BLOCKS 4                  /* more than the driver's TX queue (CONFIG_I2S_NRFX_TX_BLOCK_COUNT) plus the block in flight */
#define RAMP_SAMPLES 48                /* 3 ms */
#define AMPLITUDE 14000                /* of 32767: loud enough for a clip on a collar, far from clipping the amplifier */
#define SOFT_AMPLITUDE 6000            /* the Done cue is "soft" */
#define TWO_PI 6.28318530718f

BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(i2s0)), "CONFIG_MF_CUE_TONE needs the board's i2s0 node (boards/xiao_sense/mf.overlay)");

K_MEM_SLAB_DEFINE_STATIC(slab, BLOCK_BYTES, SLAB_BLOCKS, 4);
K_MSGQ_DEFINE(queue, sizeof(uint8_t), 4, 1);
K_THREAD_STACK_DEFINE(tone_stack, 1536);
static struct k_thread tone_thread;
static const struct device *const i2s_dev = DEVICE_DT_GET(DT_NODELABEL(i2s0));
static bool ready;

/* One block of `FRAMES` frames: a sine (hz > 0) from sample `at` of a beep that is `len` samples long, or silence. */
static int put_block(uint16_t hz, int amp, uint32_t at, uint32_t len)
{
	void *buf;
	int16_t *s;
	int rc = k_mem_slab_alloc(&slab, &buf, K_MSEC(200));

	if (rc != 0) {
		return rc;
	}
	s = buf;
	for (uint32_t i = 0; i < FRAMES; i++) {
		int16_t v = 0;
		uint32_t n = at + i;

		if (hz && n < len) {
			float g = 1.0f;

			if (n < RAMP_SAMPLES) {
				g = (float)n / RAMP_SAMPLES;
			} else if (len - n < RAMP_SAMPLES) {
				g = (float)(len - n) / RAMP_SAMPLES;
			}
			v = (int16_t)(g * (float)amp * sinf(TWO_PI * (float)hz * (float)n / (float)RATE));
		}
		s[2 * i] = v;
		s[2 * i + 1] = v;
	}
	rc = i2s_write(i2s_dev, buf, BLOCK_BYTES);
	if (rc != 0) {
		k_mem_slab_free(&slab, buf);
	}
	return rc;
}

static void play(mf_cue_t kind)
{
	const mf_cue_def_t *d = mf_cue_def(kind);
	int amp = kind == MF_CUE_DONE ? SOFT_AMPLITUDE : AMPLITUDE;
	bool started = false;
	int rc = 0;

	if (!d || d->ntone == 0) {
		return;
	}
	for (uint8_t t = 0; t < d->ntone && rc == 0; t++) {
		uint32_t len = (uint32_t)d->tone[t].ms * RATE / 1000u;
		uint32_t blocks = (len + FRAMES - 1) / FRAMES;

		for (uint32_t b = 0; b < blocks && rc == 0; b++) {
			rc = put_block(d->tone[t].hz, amp, b * FRAMES, len);
			if (rc == 0 && !started && b + 1 >= 2) {              /* two blocks queued: start (the driver needs data before the trigger) */
				rc = i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_START);
				started = rc == 0;
			}
		}
	}
	if (rc == 0 && !started) {
		rc = i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_START);
		started = rc == 0;
	}
	if (rc != 0) {
		LOG_WRN("cue tone stopped early: %d", rc);
		(void)i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_DROP);
		return;
	}
	(void)i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_DRAIN);        /* plays what is queued, then the amplifier is idle */
}

static void tone_main(void *a, void *b, void *c)
{
	uint8_t kind;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		k_msgq_get(&queue, &kind, K_FOREVER);
		play((mf_cue_t)kind);
	}
}

int mf_port_tone_init(void)
{
	struct i2s_config cfg = {
		.word_size = 16,
		.channels = CHANNELS,
		.format = I2S_FMT_DATA_FORMAT_I2S,
		.options = I2S_OPT_BIT_CLK_MASTER | I2S_OPT_FRAME_CLK_MASTER,
		.frame_clk_freq = RATE,
		.mem_slab = &slab,
		.block_size = BLOCK_BYTES,
		.timeout = 200,
	};
	int rc;

	if (!device_is_ready(i2s_dev)) {
		return -ENODEV;
	}
	rc = i2s_configure(i2s_dev, I2S_DIR_TX, &cfg);
	if (rc != 0) {
		LOG_ERR("I2S configure failed: %d", rc);
		return rc;
	}
	k_thread_create(&tone_thread, tone_stack, K_THREAD_STACK_SIZEOF(tone_stack), tone_main, NULL, NULL, NULL, CONFIG_MF_THREAD_PRIORITY + 1, 0, K_NO_WAIT);
	k_thread_name_set(&tone_thread, "mf_tone");
	ready = true;
	return 0;
}

bool mf_port_tone_play(mf_cue_t kind)
{
	uint8_t k = (uint8_t)kind;

	return ready && k_msgq_put(&queue, &k, K_NO_WAIT) == 0;
}
