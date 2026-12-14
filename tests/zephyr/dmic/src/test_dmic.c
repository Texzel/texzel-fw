/*
 * The audio path on native_sim, fed from recorded DMA buffers (tests/fixtures/audio, see make_dma_fixtures.py: built from the shared speech
 * recording in the formats the ESP32-S3 receiver writes, not captured on a board):
 *
 *   PDM scenario   the DMA buffer holds 16 bit samples (the receiver's hardware filter output)
 *   I2S scenario   the DMA buffer holds 32 bit words, a 24 bit sample in the top 24 bits
 *
 * Both go through the driver's core (request check, plan, conversion to 16 bit PCM, blocks) and, in the second test, through
 * ports/zephyr/mf_audio_dmic.c and the speech detector exactly as the application uses them.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/audio/dmic.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "dmic_esp32_i2s_sim.h"
#include "mf_vad.h"
#include "mf_zephyr.h"

static const uint8_t fixture[] = {
#include "dma_fixture.inc"
};

#define DMIC DEVICE_DT_GET(DT_ALIAS(dmic0))
#define SAMPLE_BYTES (IS_ENABLED(CONFIG_TEST_DMIC_I2S) ? 4 : 2)
#define SAMPLES (sizeof(fixture) / SAMPLE_BYTES)
#define BLOCK_SAMPLES MF_FRAME_SAMPLES
#define BLOCK_BYTES (BLOCK_SAMPLES * sizeof(int16_t))
#define PCM_RATE 16000

K_MEM_SLAB_DEFINE_STATIC(slab, 4096, 8, 4);

/* What sample i of the recording is as 16 bit PCM */
static int16_t expected(size_t i)
{
	i %= SAMPLES;
	if (IS_ENABLED(CONFIG_TEST_DMIC_I2S)) {
		int32_t word;

		memcpy(&word, &fixture[i * 4], 4);
		return (int16_t)(word >> 16);
	}
	int16_t s;

	memcpy(&s, &fixture[i * 2], 2);
	return s;
}

static int configure(uint32_t block_bytes, uint8_t width, uint32_t min_clk, uint32_t max_clk)
{
	struct pcm_stream_cfg stream = {
		.pcm_rate = PCM_RATE,
		.pcm_width = width,
		.block_size = block_bytes,
		.mem_slab = &slab,
	};
	struct dmic_cfg cfg = {
		.io = {.min_pdm_clk_freq = min_clk, .max_pdm_clk_freq = max_clk, .min_pdm_clk_dc = 40, .max_pdm_clk_dc = 60},
		.streams = &stream,
		.channel = {.req_num_streams = 1, .req_num_chan = 1},
	};

	cfg.channel.req_chan_map_lo = dmic_build_channel_map(0, 0, PDM_CHAN_LEFT);
	return dmic_configure(DMIC, &cfg);
}

static void before(void *fixture_unused)
{
	ARG_UNUSED(fixture_unused);
	(void)dmic_trigger(DMIC, DMIC_TRIGGER_STOP);
}

ZTEST_SUITE(mf_dmic, NULL, NULL, before, before, NULL);

ZTEST(mf_dmic, test_blocks_are_the_recording_as_pcm)
{
	zassert_true(device_is_ready(DMIC));
	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	zassert_ok(configure(BLOCK_BYTES, 16, 1000000, 3500000));
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_START));

	for (size_t b = 0; b < 100; b++) {          /* 2 s, past the end of the 5 s recording's first loop point is not reached; wraps are tested below */
		void *block;
		size_t size;
		const int16_t *pcm;

		zassert_ok(dmic_read(DMIC, 0, &block, &size, 100), "block %zu", b);
		zassert_equal(size, BLOCK_BYTES);
		pcm = block;
		for (size_t i = 0; i < BLOCK_SAMPLES; i++) {
			zassert_equal(pcm[i], expected(b * BLOCK_SAMPLES + i), "block %zu sample %zu", b, i);
		}
		k_mem_slab_free(&slab, block);
	}
	zassert_equal(esp32_dmic_sim_dropped(DMIC), 0);
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_STOP));
}

ZTEST(mf_dmic, test_the_recording_loops)
{
	size_t total_blocks = SAMPLES / BLOCK_SAMPLES;

	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	zassert_ok(configure(BLOCK_BYTES, 16, 1000000, 3500000));
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_START));
	for (size_t b = 0; b < total_blocks + 3; b++) {
		void *block;
		size_t size;

		zassert_ok(dmic_read(DMIC, 0, &block, &size, 100));
		zassert_equal(((const int16_t *)block)[7], expected(b * BLOCK_SAMPLES + 7), "block %zu", b);
		k_mem_slab_free(&slab, block);
	}
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_STOP));
}

ZTEST(mf_dmic, test_requests_the_hardware_cannot_serve_are_refused)
{
	zassert_equal(configure(BLOCK_BYTES, 24, 1000000, 3500000), -EINVAL, "24 bit PCM");
	zassert_equal(configure(BLOCK_BYTES + 2, 16, 1000000, 3500000), 0, "an odd number of frames is fine for mono");
	zassert_equal(configure(BLOCK_BYTES + 1, 16, 1000000, 3500000), -EINVAL, "half a sample");
	zassert_equal(configure(4096, 16, 1000000, 3500000), -EINVAL, "more than one DMA buffer");
	if (!IS_ENABLED(CONFIG_TEST_DMIC_I2S)) {
		zassert_equal(configure(BLOCK_BYTES, 16, 2000000, 3500000), -EINVAL, "the PDM clock (1.024 MHz) is below the microphone's range");
	}
	zassert_ok(configure(BLOCK_BYTES, 16, 1000000, 3500000));
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_START));
	zassert_equal(configure(BLOCK_BYTES, 16, 1000000, 3500000), -EBUSY, "configured while running");
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_STOP));
}

/* light sleep stops the clocks the receiver and its DMA channel run on, so the driver holds the power lock exactly while a run goes */
ZTEST(mf_dmic, test_the_light_sleep_lock_is_held_exactly_while_the_dma_runs)
{
	zassert_ok(configure(BLOCK_BYTES, 16, 1000000, 3500000));
	zassert_false(esp32_dmic_sim_pm_locked(DMIC), "no lock before a run");
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_START));
	zassert_true(esp32_dmic_sim_pm_locked(DMIC), "locked while it runs");
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_START), "a second START changes nothing");
	zassert_true(esp32_dmic_sim_pm_locked(DMIC));
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_STOP));
	zassert_false(esp32_dmic_sim_pm_locked(DMIC), "given back at STOP");
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_STOP), "a second STOP changes nothing");
	zassert_false(esp32_dmic_sim_pm_locked(DMIC));

	/* a START that fails must not leave the SoC unable to sleep for ever */
	esp32_dmic_sim_fail_next_start(DMIC);
	zassert_equal(dmic_trigger(DMIC, DMIC_TRIGGER_START), -EIO);
	zassert_false(esp32_dmic_sim_pm_locked(DMIC), "a failed START gives the lock back");
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_START), "and the next START works");
	zassert_true(esp32_dmic_sim_pm_locked(DMIC));
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_STOP));
	zassert_false(esp32_dmic_sim_pm_locked(DMIC));
}

ZTEST(mf_dmic, test_a_block_nobody_collects_is_dropped_not_overwritten)
{
	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	zassert_ok(configure(BLOCK_BYTES, 16, 1000000, 3500000));
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_START));
	k_msleep(20 * 10);                          /* ten blocks and nobody reads: the queue (4) is full */
	zassert_true(esp32_dmic_sim_dropped(DMIC) >= 5, "dropped %u", (unsigned int)esp32_dmic_sim_dropped(DMIC));
	for (size_t b = 0; b < 4; b++) {            /* the blocks that were kept are the first ones, intact */
		void *block;
		size_t size;

		zassert_ok(dmic_read(DMIC, 0, &block, &size, 0));
		zassert_equal(((const int16_t *)block)[3], expected(b * BLOCK_SAMPLES + 3));
		k_mem_slab_free(&slab, block);
	}
	zassert_equal(dmic_read(DMIC, 0, &(void *){NULL}, &(size_t){0}, 0), -EAGAIN);
	zassert_ok(dmic_trigger(DMIC, DMIC_TRIGGER_STOP));
}

/* The port starts one reader thread, so it is initialised once for every test that uses it, and it configures the microphone with its own
 * memory slab. The tests that configure the microphone themselves (with the slab above) would take that away, so every test that uses the
 * port is named test_port_* and Zephyr runs the suite in name order: they all run before test_requests_* reconfigures the microphone. */
static mf_audio_t *port(void)
{
	static mf_audio_t audio;
	static bool up;

	if (!up) {
		zassert_ok(mf_port_audio_init(&audio));
		up = true;
	}
	return &audio;
}

static mf_audio_gaps_t gaps_of(mf_audio_t *audio)
{
	mf_audio_gaps_t g;

	zassert_not_null(audio->gaps);
	audio->gaps(audio->ctx, &g);
	return g;
}

/* The application's own path: mf_audio_dmic.c (20 ms frames, the first ones dropped while a microphone starts), then the speech detector */
ZTEST(mf_dmic, test_port_hears_the_speech)
{
	mf_audio_t audio = *port();
	mf_vad_t vad;
	mf_vad_out_t out;
	static int16_t pcm[MF_FRAME_SAMPLES];
	size_t good = 0;
	bool onset = false;
	uint32_t lost_before = gaps_of(&audio).lost_samples;

	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	zassert_not_null(audio.power);
	zassert_ok(audio.power(audio.ctx, true));
	mf_vad_init(&vad);
	for (int tick = 0; tick < 960; tick++) {            /* polled every 5 ms, as the application does (a 20 ms sleep would fall behind the 20 ms blocks) */
		int rc;

		k_msleep(5);
		rc = audio.read_frame(audio.ctx, pcm);
		zassert_true(rc >= 0, "read_frame %d", rc);
		if (rc == 1) {
			/* the application drops the first 5 blocks of a start (the microphone is still settling), so frame n is block n + 5 */
			size_t first = (good + 5) * MF_FRAME_SAMPLES;

			if (pcm[0] != expected(first)) {
				size_t at = 0;

				while (at < SAMPLES && !(expected(at) == pcm[0] && expected(at + 1) == pcm[1] && expected(at + 2) == pcm[2])) {
					at++;
				}
				TC_PRINT("frame %zu tick %d wanted sample %zu, got sample %zu (block %zu of %zu), dropped %u, uptime %lld\n", good, tick, first,
					 at, at / MF_FRAME_SAMPLES, first / MF_FRAME_SAMPLES, (unsigned int)esp32_dmic_sim_dropped(DMIC), k_uptime_get());
			}
			zassert_equal(pcm[0], expected(first));
			zassert_equal(pcm[MF_FRAME_SAMPLES - 1], expected(first + MF_FRAME_SAMPLES - 1));
			mf_vad_frame(&vad, pcm, 9, 10, &out);
			onset = onset || out.onset;
			good++;
		}
	}
	zassert_ok(audio.power(audio.ctx, false));
	zassert_true(good > 200, "frames %zu", good);
	zassert_true(onset, "the speech detector never started on the recording");
	zassert_equal(esp32_dmic_sim_dropped(DMIC), 0);
	zassert_equal(gaps_of(&audio).lost_samples, lost_before, "the port counted a gap in a clean run");
}

/* ---------------------------------------------------------------- samples lost on the way */

/* The application's loop for `ms`: poll every 5 ms and take every frame, so nothing queues up behind it. */
static void pump(mf_audio_t *audio, int ms)
{
	static int16_t pcm[MF_FRAME_SAMPLES];

	for (int t = 0; t < ms; t += 5) {
		k_msleep(5);
		while (audio->read_frame(audio->ctx, pcm) > 0) {
		}
	}
}

/* One run of the microphone with `holes[i]` DMA interrupts missing, one hole after each 300 ms. The totals are cumulative, so the run is
 * judged by what it added. */
static void run_with_holes(const uint32_t *holes, size_t n, uint32_t lost_blocks, uint32_t gaps, uint32_t longest_blocks)
{
	mf_audio_t *audio = port();
	mf_audio_gaps_t before, after;

	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	before = gaps_of(audio);
	zassert_ok(audio->power(audio->ctx, true));
	pump(audio, 300);
	for (size_t i = 0; i < n; i++) {
		esp32_dmic_sim_skip(DMIC, holes[i]);
		pump(audio, 300);
	}
	zassert_ok(audio->power(audio->ctx, false));
	after = gaps_of(audio);
	zassert_true(after.blocks - before.blocks > 10, "blocks %u", (unsigned int)(after.blocks - before.blocks));
	zassert_equal(after.lost_samples - before.lost_samples, lost_blocks * MF_FRAME_SAMPLES, "lost %u",
		      (unsigned int)(after.lost_samples - before.lost_samples));
	zassert_equal(after.gaps - before.gaps, gaps);
	zassert_true(after.longest_gap_samples >= longest_blocks * MF_FRAME_SAMPLES);
}

ZTEST(mf_dmic, test_port_counts_no_gap_in_a_clean_run)
{
	run_with_holes(NULL, 0, 0, 0, 0);
	zassert_equal(esp32_dmic_sim_dropped(DMIC), 0);
}

ZTEST(mf_dmic, test_port_counts_one_injected_gap_exactly)
{
	static const uint32_t holes[] = {1};

	run_with_holes(holes, 1, 1, 1, 1);
}

ZTEST(mf_dmic, test_port_counts_many_injected_gaps_exactly)
{
	static const uint32_t holes[] = {1, 3, 7, 2, 1, 12};          /* 26 blocks in 6 gaps, the longest 12 */

	run_with_holes(holes, ARRAY_SIZE(holes), 26, 6, 12);
	zassert_equal(gaps_of(port()).longest_gap_samples, 12 * MF_FRAME_SAMPLES, "the longest gap over every run so far");
}

/* Nobody collects the frames: the application's queue and the driver's blocks run out, so the driver drops the rest. The port sees that as
 * a gap too, and every block not delivered is counted once, whoever dropped it. */
ZTEST(mf_dmic, test_port_counts_blocks_nobody_collects)
{
	mf_audio_t *audio = port();
	mf_audio_gaps_t before, after;
	uint32_t dropped;

	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	before = gaps_of(audio);
	zassert_ok(audio->power(audio->ctx, true));
	k_msleep(410);
	zassert_ok(audio->power(audio->ctx, false));
	after = gaps_of(audio);
	dropped = esp32_dmic_sim_dropped(DMIC);
	zassert_true(dropped >= 5, "dropped %u", (unsigned int)dropped);
	zassert_equal(after.lost_samples - before.lost_samples, dropped * MF_FRAME_SAMPLES, "lost %u, the driver dropped %u blocks",
		      (unsigned int)(after.lost_samples - before.lost_samples), (unsigned int)dropped);
}

#ifdef CONFIG_MF_MIC_SLEEP
/* ---------------------------------------------------------------- the microphone's sleep (CONFIG_MF_MIC_SLEEP), with the WAKE pin on a GPIO emulator */

#define USER DT_PATH(zephyr_user)
static const struct gpio_dt_spec wake_pin = GPIO_DT_SPEC_GET(USER, mic_aad_wake_gpios);
static const struct gpio_dt_spec clk_pin = GPIO_DT_SPEC_GET(USER, mic_aad_clk_gpios);
static const struct gpio_dt_spec thsel_pin = GPIO_DT_SPEC_GET(USER, mic_aad_thsel_gpios);

static bool wd_expects_audio(void)
{
	uint32_t seen;

	return mf_port_wd_audio(&seen);
}

/* Milliseconds until the port delivers a frame, reading every millisecond; -1 when none comes in `limit_ms`. */
static int first_frame_ms(mf_audio_t *audio, int16_t *pcm, int limit_ms)
{
	for (int t = 0; t < limit_ms; t++) {
		if (audio->read_frame(audio->ctx, pcm) > 0) {
			return t;
		}
		k_msleep(1);
	}
	return -1;
}

ZTEST(mf_dmic, test_port_sleeps_wakes_on_the_pin_and_loses_little_at_the_wake)
{
	mf_audio_t *audio = port();
	static int16_t pcm[MF_FRAME_SAMPLES];
	mf_audio_gaps_t before, after;
	int ms;
	static int16_t constant[16000];

	zassert_not_null(audio->sleep_enter);
	zassert_not_null(audio->sleep_exit);
	zassert_not_null(audio->sleep_wake);
	for (size_t i = 0; i < ARRAY_SIZE(constant); i++) {
		constant[i] = 1000;
	}
	esp32_dmic_sim_source(DMIC, (const uint8_t *)constant, sizeof(constant));
	zassert_ok(audio->power(audio->ctx, true));
	pump(audio, 300);
	zassert_true(wd_expects_audio());
	zassert_equal(audio->sleep_wake(audio->ctx), -ENODEV, "not asleep");
	before = gaps_of(audio);

	zassert_ok(audio->sleep_enter(audio->ctx, 3));
	zassert_false(wd_expects_audio(), "a sleeping microphone gives no frames: the supervisor must not expect any");
	zassert_equal(gpio_emul_output_get(clk_pin.port, clk_pin.pin), 1, "PDMCLK parked high");
	zassert_equal(gpio_emul_output_get(thsel_pin.port, thsel_pin.pin), 1, "THSEL parked high");
	for (int i = 0; i < 20; i++) {
		k_msleep(20);
		zassert_equal(audio->read_frame(audio->ctx, pcm), 0, "no frame while asleep");
	}
	zassert_equal(audio->sleep_wake(audio->ctx), 0, "no sound: no edge, the pin is low");

	zassert_ok(gpio_emul_input_set_dt(&wake_pin, 1));                     /* sound over the threshold */
	zassert_equal(audio->sleep_wake(audio->ctx), 3, "an edge and the pin high");
	zassert_equal(audio->sleep_wake(audio->ctx), 2, "the edge is reported once, the level stays");
	zassert_ok(gpio_emul_input_set_dt(&wake_pin, 0));

	zassert_ok(audio->sleep_exit(audio->ctx));
	zassert_true(wd_expects_audio(), "from the restart on the supervisor expects the reader");
	zassert_ok(audio->sleep_exit(audio->ctx), "a second exit changes nothing");
	zassert_equal(audio->sleep_wake(audio->ctx), -ENODEV);
	ms = first_frame_ms(audio, pcm, 200);
	zassert_true(ms >= 0 && ms <= 45, "the first frame came after %d ms: the supply never went off, so none of the 100 ms of dropped blocks of a cold start", ms);
	for (int i = 0; i < 160; i++) {
		zassert_equal(pcm[i], 0, "the first 10 ms of the first block are zeroed (sample %d)", i);
	}
	for (int i = 160; i < MF_FRAME_SAMPLES; i++) {
		zassert_equal(pcm[i], 1000, "the rest of the first block is audio, sample %d", i);          /* the source is a constant */
	}
	pump(audio, 300);
	after = gaps_of(audio);
	zassert_equal(after.lost_samples, before.lost_samples, "the time asleep is not a gap");
	zassert_equal(after.gaps, before.gaps);
	zassert_ok(audio->power(audio->ctx, false));
}

ZTEST(mf_dmic, test_port_shut_down_while_asleep_and_started_again)
{
	mf_audio_t *audio = port();
	static int16_t pcm[MF_FRAME_SAMPLES];

	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	zassert_ok(audio->power(audio->ctx, true));
	pump(audio, 100);
	zassert_ok(audio->sleep_enter(audio->ctx, 0));
	zassert_ok(audio->sleep_enter(audio->ctx, 5), "a second enter while asleep changes nothing");
	zassert_ok(audio->power(audio->ctx, false), "power off while asleep");
	zassert_false(wd_expects_audio());
	zassert_equal(audio->sleep_wake(audio->ctx), -ENODEV);
	zassert_ok(audio->power(audio->ctx, true));
	zassert_true(first_frame_ms(audio, pcm, 400) >= 0, "a cold start works after a sleep");
	pump(audio, 100);
	zassert_ok(audio->sleep_enter(audio->ctx, 15));                       /* it writes everything again: the supply went off in between */
	zassert_ok(audio->sleep_exit(audio->ctx));
	zassert_true(first_frame_ms(audio, pcm, 100) >= 0);
	zassert_ok(audio->power(audio->ctx, false));
}

ZTEST(mf_dmic, test_port_a_failed_restart_is_reported_and_tried_again)
{
	mf_audio_t *audio = port();
	static int16_t pcm[MF_FRAME_SAMPLES];

	esp32_dmic_sim_source(DMIC, fixture, sizeof(fixture));
	zassert_ok(audio->power(audio->ctx, true));
	pump(audio, 100);
	zassert_ok(audio->sleep_enter(audio->ctx, 2));
	esp32_dmic_sim_fail_next_start(DMIC);
	zassert_equal(audio->sleep_exit(audio->ctx), -EIO, "the restart failed: the caller is told");
	zassert_true(wd_expects_audio(), "and the supervisor now expects the reader, so a microphone that should run and does not is caught");
	zassert_ok(audio->sleep_exit(audio->ctx), "the next try works");
	zassert_true(first_frame_ms(audio, pcm, 100) >= 0);
	zassert_ok(audio->power(audio->ctx, false));
}
#endif /* CONFIG_MF_MIC_SLEEP */
