/*
 * Idle wake ups (step 0). The application used to poll every 5 ms, which keeps the CPU out of tickless idle on every board: 200
 * wake ups a second whatever the device was doing. The loop is now event driven (mf_app_run: audio blocks, the button and the relay link
 * wake it, and timers only for real deadlines).
 *
 * What is counted is the CPU going idle, which the kernel reports through sys_trace_idle_user (CONFIG_TRACING_USER): every idle entry is
 * one sleep that a wake up ended, on native_sim as on a board. Three states are measured over ten simulated seconds and printed:
 *
 *   polled    the old loop (poll, sleep 5 ms), kept here as the reference
 *   silence   the application recording a quiet room: the microphone runs, the detector listens, nothing is kept
 *   idle      the microphone stopped: nothing but timers
 *
 * The bound: no more wake ups than audio frames plus timers.
 */
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "mf_app.h"
#include "mf_zephyr.h"

static volatile uint32_t idle_entries;

void sys_trace_idle_user(void)
{
	idle_entries++;
}

static mf_app_t *app;
K_THREAD_STACK_DEFINE(stack, CONFIG_MF_STACK_SIZE);
static struct k_thread thread;

static void polled(void *a, void *b, void *c)
{
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		mf_app_poll(a);
		k_msleep(5);
	}
}

static void event_driven(void *a, void *b, void *c)
{
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	mf_app_run(a);
}

static void start(k_thread_entry_t fn)
{
	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), fn, app, NULL, NULL, CONFIG_MF_THREAD_PRIORITY, 0, K_NO_WAIT);
}

static void stop(void)
{
	k_thread_abort(&thread);
}

struct sample {
	uint32_t wakeups, frames;
};

static struct sample measure(const char *name, uint32_t ms)
{
	uint32_t i0 = idle_entries;
	uint64_t f0 = mf_sim_audio_frames();
	struct sample s;

	k_msleep(ms);
	s.wakeups = idle_entries - i0;
	s.frames = (uint32_t)(mf_sim_audio_frames() - f0);
	printk("WAKEUPS %-8s %4u in %u ms = %u per second (audio frames %u)\n", name, s.wakeups, ms, s.wakeups * 1000u / ms, s.frames);
	return s;
}

/* The timers a quiet loop is allowed: the card check every 2 s, the battery check every minute, the schedule's changes. */
static uint32_t timers(uint32_t ms)
{
	return ms / 2000u + ms / 60000u + 4u;
}

static void *suite_setup(void)
{
	app = mf_app_get();
	zassert_true(IS_ENABLED(CONFIG_TICKLESS_KERNEL), "the wake ups below mean nothing without tickless idle");
	zassert_ok(mf_app_init(app, mf_app_model()));
	zassert_ok(mf_store_format(mf_app_store(app)), "a mounted card, so the recorder is fed (and keeps nothing: the room is quiet)");
	return NULL;
}

ZTEST_SUITE(mf_wake, NULL, suite_setup, NULL, NULL, NULL);

#define WINDOW_MS 10000u

/* The reference: the poll that was there. */
ZTEST(mf_wake, test_01_the_old_poll_wakes_200_times_a_second)
{
	struct sample s;

	start(polled);
	k_msleep(1000);
	s = measure("polled", WINDOW_MS);
	stop();
	zassert_true(s.wakeups >= 180u * WINDOW_MS / 1000u, "a 5 ms poll is 200 a second, got %u", s.wakeups);
}

/* Recording silence: one wake up per audio block and a few timers, nothing else. */
ZTEST(mf_wake, test_02_silence_wakes_once_per_frame)
{
	struct sample s;
	mf_wake_stats_t w0, w1;

	start(event_driven);
	k_msleep(1000);
	mf_app_wake_stats(app, &w0);
	s = measure("silence", WINDOW_MS);
	mf_app_wake_stats(app, &w1);
	zassert_true(s.frames >= 480u * WINDOW_MS / 10000u, "the microphone ran: %u frames", s.frames);
	zassert_true(s.wakeups <= s.frames + timers(WINDOW_MS), "%u wake ups for %u frames", s.wakeups, s.frames);
	zassert_true(w1.audio - w0.audio >= s.frames - 2, "the frames are what woke the loop");
	zassert_true(w1.timer - w0.timer <= timers(WINDOW_MS), "timer wake ups: %u", w1.timer - w0.timer);
	zassert_true(s.wakeups < 60u * WINDOW_MS / 1000u, "far below the old poll");
}

/* Idle: the microphone stopped. Only deadlines wake the loop. */
ZTEST(mf_wake, test_03_idle_wakes_only_for_timers)
{
	struct sample s;

	zassert_ok(mf_app_hal(app)->audio.power(mf_app_hal(app)->audio.ctx, false));
	k_msleep(1000);
	s = measure("idle", WINDOW_MS);
	zassert_equal(s.frames, 0u);
	zassert_true(s.wakeups <= timers(WINDOW_MS), "%u wake ups with nothing to do", s.wakeups);
}

/* An event still gets an answer at once, though the loop was asleep with no deadline near: the relay link and the button wake it. */
ZTEST(mf_wake, test_04_the_relay_and_the_button_wake_the_loop)
{
	mf_wake_stats_t w0, w1;
	uint8_t buf[MF_PORT_MSG_MAX];
	size_t n;
	int answers = 0;
	const char *format = "{\"cmd\":\"format_card\",\"confirmed\":true}";

	mf_app_wake_stats(app, &w0);
	mf_sim_ble_connect("AA:BB:CC:DD:EE:02");
	k_msleep(5);                                                         /* no poll interval to wait for: the answer is there at once */
	while ((n = mf_sim_ble_take(buf, sizeof(buf))) > 0) {
		answers++;
	}
	zassert_true(answers >= 2, "capability and status on connect, got %d", answers);
	mf_sim_ble_write((const uint8_t *)format, strlen(format));
	k_msleep(5);
	answers = 0;
	while ((n = mf_sim_ble_take(buf, sizeof(buf))) > 0) {
		answers++;
	}
	zassert_true(answers >= 1, "a command is answered without waiting for a poll");
	mf_sim_button_set(true);
	k_msleep(5);
	mf_sim_button_set(false);
	k_msleep(5);
	mf_sim_ble_disconnect();
	k_msleep(5);
	mf_app_wake_stats(app, &w1);
	zassert_true(w1.ble - w0.ble >= 3, "connect, command and disconnect woke it: %u", w1.ble - w0.ble);
	zassert_true(w1.button - w0.button >= 2, "both button edges woke it: %u", w1.button - w0.button);
	stop();
}
