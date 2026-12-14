/*
 * Interface 2 on native_sim: a microphone that plays a recording.
 *
 *   --audio=<path>   16 kHz, mono, 16 bit little endian, raw (Kconfig MF_SIM_AUDIO_PATH by default). It loops.
 *
 * With no recording the microphone hears a quiet room: low level noise from a fixed seed, which the speech detector learns as its
 * background and never starts on.
 *
 * Frames come at the pace of the simulated clock: one every 20 ms, so a run is as fast as the host and always the same. A frame the
 * application did not collect in time is not lost and not repeated: the stand in catches up, as a driver with queued blocks does.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "cmdline.h"
#include "mf_gap.h"
#include "mf_sim_host.h"
#include "mf_zephyr.h"
#include "soc.h"

LOG_MODULE_REGISTER(mf_sim_audio, LOG_LEVEL_INF);

static char *audio_path = CONFIG_MF_SIM_AUDIO_PATH;
static const int16_t *clip;
static size_t clip_samples;
static size_t clip_pos;
static uint64_t delivered;
static uint32_t noise_state = 12345u;
static bool powered = true;
static bool dead;                         /* a test: the microphone delivers nothing (the self test of a trial boot) */
static int64_t t0_ms;
static bool started;
static bool tone_on;
static bool quiet;                       /* the room goes quiet: the recording stops playing (it picks up where it left off) */
static uint32_t tone_n;

/* Injected overruns: --audio_gaps=<block>:<count>,... loses `count` 20 ms blocks starting at block number `block` (counted from
 * the first block the microphone makes). The simulated DMA interrupt does not come for them and their samples never reach the
 * application, which is what an overrun does. The gap counter (core/mf_gap.h) is fed from the interrupt, as on a board. */
#define MAX_HOLES 32
static char *gap_spec;
static struct {
	uint32_t at, n;
} holes[MAX_HOLES];
static unsigned int nholes;
static uint32_t tick_n;                  /* blocks the interrupt has counted, the lost ones included */
static mf_gap_t gap;

static void parse_holes(void)
{
	const char *p = gap_spec;

	nholes = 0;
	while (p && *p && nholes < MAX_HOLES) {
		char *end;
		unsigned long at = strtoul(p, &end, 10), n;

		if (*end != ':') {
			break;
		}
		n = strtoul(end + 1, &end, 10);
		holes[nholes].at = at;
		holes[nholes].n = n;
		nholes++;
		p = *end == ',' ? end + 1 : end;
	}
}

static bool in_hole(uint32_t block)
{
	for (unsigned int i = 0; i < nholes; i++) {
		if (block >= holes[i].at && block < holes[i].at + holes[i].n) {
			return true;
		}
	}
	return false;
}

static int16_t noise(void)
{
	noise_state = noise_state * 1664525u + 1013904223u;
	return (int16_t)(((int32_t)(noise_state >> 16) % 33) - 16);     /* about -90 dBFS */
}

static int read_frame(void *ctx, int16_t *pcm)
{
	ARG_UNUSED(ctx);
	if (!powered || dead) {
		return 0;
	}
	if (!started) {
		started = true;
		t0_ms = k_uptime_get();
	}
	for (unsigned int i = 0; i < nholes; i++) {                 /* the blocks of an injected overrun are skipped, not delivered */
		if (holes[i].at == delivered) {
			delivered += holes[i].n;
			clip_pos = clip_samples ? (clip_pos + (size_t)holes[i].n * MF_FRAME_SAMPLES) % clip_samples : 0;
			tone_n += holes[i].n * MF_FRAME_SAMPLES;
		}
	}
	if ((int64_t)delivered * 20 > k_uptime_get() - t0_ms) {
		return 0;                 /* the next frame is not complete yet */
	}
	for (size_t i = 0; i < MF_FRAME_SAMPLES; i++) {
		if (tone_on) {
			/* 1 kHz at 16 kHz is 16 samples to the cycle: a phone playing the reference tone beside the microphone */
			static const int16_t cycle[16] = {0, 3061, 5657, 7391, 8000, 7391, 5657, 3061, 0, -3061, -5657, -7391, -8000, -7391, -5657, -3061};

			pcm[i] = (int16_t)(cycle[tone_n++ % 16u] + noise());
		} else if (clip_samples && !quiet) {
			pcm[i] = clip[clip_pos];
			clip_pos = (clip_pos + 1) % clip_samples;
		} else {
			pcm[i] = noise();
		}
	}
	delivered++;
	return 1;
}

/* The DMA interrupt of a board: one every 20 ms while the microphone runs, and nothing else wakes the application for audio. */
static void block_ready(struct k_timer *t)
{
	ARG_UNUSED(t);
	if (in_hole(tick_n++)) {                  /* the interrupt that never came */
		return;
	}
	mf_gap_block(&gap, k_uptime_get() * 1000);
	mf_port_wake(MF_WAKE_AUDIO);
}

K_TIMER_DEFINE(block_timer, block_ready, NULL);

static bool fail_power;

void mf_sim_audio_fail_power(bool on)
{
	fail_power = on;
}

static int power(void *ctx, bool on)
{
	ARG_UNUSED(ctx);
	if (on && fail_power) {                   /* a microphone whose supply or clock does not come up when the recorder switches it on */
		return -EIO;
	}
	if (on && !powered) {
		t0_ms = k_uptime_get() - (int64_t)delivered * 20;     /* no burst of frames for the time it was off */
		tick_n = (uint32_t)delivered;                         /* the block numbers of the interrupt and of the reader agree again */
	}
	if (on) {
		mf_gap_restart(&gap);
		if (!started) {
			started = true;
			t0_ms = k_uptime_get();       /* the first block is due 20 ms after the start, when the timer fires */
		}
		k_timer_start(&block_timer, K_MSEC(20), K_MSEC(20));
	} else {
		k_timer_stop(&block_timer);
		mf_gap_stop(&gap, k_uptime_get() * 1000);
	}
	powered = on;
	return 0;
}

static void gaps(void *ctx, mf_audio_gaps_t *out)
{
	ARG_UNUSED(ctx);
	mf_gap_get(&gap, out);
}

static bool fail_init;

void mf_sim_audio_fail_init(bool on)
{
	fail_init = on;
}

int mf_port_audio_init(mf_audio_t *a)
{
	if (fail_init) {                          /* a microphone that does not start */
		return -ENODEV;
	}
	if (audio_path == NULL) {     /* the command line parser resets an option it does not find */
		audio_path = CONFIG_MF_SIM_AUDIO_PATH;
	}
	if (audio_path[0] != '\0') {
		uint8_t *data;
		size_t n = mf_host_file_load(audio_path, &data);

		if (n < sizeof(int16_t) * MF_FRAME_SAMPLES) {
			LOG_ERR("recording %s is missing or shorter than one frame", audio_path);
			return -ENOENT;
		}
		clip = (const int16_t *)data;
		clip_samples = n / sizeof(int16_t);
		LOG_INF("microphone plays %s, %u samples", audio_path, (unsigned int)clip_samples);
	}
	mf_gap_init(&gap);
	parse_holes();
	a->ctx = NULL;
	a->read_frame = read_frame;
	a->power = power;
	a->gaps = gaps;
	return 0;
}

uint64_t mf_sim_audio_frames(void)
{
	return delivered;
}

void mf_sim_audio_dead(bool on)
{
	dead = on;
}

static void audio_options(void)
{
	static struct args_struct_t opts[] = {
		{.option = "audio", .name = "path", .type = 's', .dest = (void *)&audio_path,
		 .descript = "Raw 16 kHz mono 16 bit recording the microphone plays in a loop"},
		{.option = "audio_gaps", .name = "block:count,...", .type = 's', .dest = (void *)&gap_spec,
		 .descript = "Overruns to inject: lose <count> 20 ms blocks starting at block number <block> of the microphone's stream"},
		ARG_TABLE_ENDMARKER,
	};

	native_add_command_line_opts(opts);
}

NATIVE_TASK(audio_options, PRE_BOOT_1, 1);

void mf_sim_audio_tone(bool on)
{
	tone_on = on;
}

void mf_sim_audio_quiet(bool on)
{
	quiet = on;
}
