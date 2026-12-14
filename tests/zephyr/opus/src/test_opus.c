/*
 * Opus on native_sim: the simulated microphone (the shared recording of speech) is encoded by the encoder of the boards (same library,
 * same settings, fixed point) and decoded again. The size of its state is checked against what the 256 KB boards reserve.
 */
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "mf_opus_check.h"
#include "mf_store.h"
#include "mf_zephyr.h"

#define FRAMES 500                                        /* 10 s of the recording */

static mf_audio_t mic;
static int16_t pcm_in[FRAMES * MF_FRAME_SAMPLES], pcm_out[FRAMES * MF_FRAME_SAMPLES];
static uint8_t packets[FRAMES][MF_MAX_PACKET];
static uint16_t lens[FRAMES];

static void *setup(void)
{
	zassert_ok(mf_port_audio_init(&mic));
	zassert_ok(mf_port_encoder_init());
	return NULL;
}

ZTEST_SUITE(mf_opus, NULL, setup, NULL, NULL, NULL);

ZTEST(mf_opus, test_the_state_fits_what_the_small_boards_reserve)
{
	int size = opus_encoder_get_size(1);

	TC_PRINT("encoder state %d bytes, reserved %d\n", size, CONFIG_MF_OPUS_STATE_BYTES);
	zassert_true(size > 0 && size <= CONFIG_MF_OPUS_STATE_BYTES);
	zassert_true(size > CONFIG_MF_OPUS_STATE_BYTES - 1024, "the reservation is within 1 KB of the need (%d of %d): trim MF_OPUS_STATE_BYTES",
		     size, CONFIG_MF_OPUS_STATE_BYTES);
}

ZTEST(mf_opus, test_the_recording_is_voice_rate_opus_and_decodes_back_to_the_same_speech)
{
	static uint8_t dec_mem[65536] __aligned(8);
	OpusDecoder *dec = (OpusDecoder *)dec_mem;
	size_t total = 0, worst = 0;
	int got = 0;

	zassert_true((size_t)opus_decoder_get_size(1) <= sizeof(dec_mem));
	zassert_equal(opus_decoder_init(dec, 16000, 1), OPUS_OK);
	while (got < FRAMES) {                                    /* the microphone paces itself on the simulated clock */
		if (mic.read_frame(mic.ctx, pcm_in + got * MF_FRAME_SAMPLES) > 0) {
			int n = mf_port_encode(NULL, pcm_in + got * MF_FRAME_SAMPLES, packets[got], MF_MAX_PACKET);

			zassert_true(n > 0, "frame %d: %d", got, n);
			lens[got] = (uint16_t)n;
			total += (size_t)n;
			worst = MAX(worst, (size_t)n);
			got++;
		} else {
			k_msleep(5);
		}
	}
	TC_PRINT("%d frames, %u bytes (%u bytes a second), largest packet %u\n", FRAMES, (unsigned int)total, (unsigned int)(total / 10),
		 (unsigned int)worst);
	zassert_between_inclusive(total / 10, 2500, 5200, "32 kbit/s is 4000 bytes a second, got %u", (unsigned int)(total / 10));
	zassert_true(worst <= 400, "no packet runs away: %u", (unsigned int)worst);

	for (int i = 0; i < FRAMES; i++) {
		int n = opus_decode(dec, packets[i], lens[i], pcm_out + i * MF_FRAME_SAMPLES, MF_FRAME_SAMPLES, 0);

		zassert_equal(n, MF_FRAME_SAMPLES, "frame %d decodes to %d samples", i, n);
	}
	mf_opus_cmp_t c = mf_opus_compare(pcm_in, pcm_out, FRAMES * MF_FRAME_SAMPLES);

	TC_PRINT("correlation %d/1000 at a lag of %d samples, level %d/1000\n", (int)(c.correlation * 1000), c.lag, (int)(c.level_ratio * 1000));
	zassert_true(c.correlation > 0.9, "the decoded speech is the recorded speech (%d/1000)", (int)(c.correlation * 1000));
	zassert_between_inclusive((int)(c.level_ratio * 100), 80, 125, "level %d%%", (int)(c.level_ratio * 100));
}
