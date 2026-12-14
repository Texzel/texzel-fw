/*
 * Interface 11 on native_sim: a watchdog that a test can look at (core/mf_watchdog.h).
 *
 * There is no chip to reset. The stand in keeps the time of the last feed and says whether the hardware timeout has run out (mf_sim_wdt_expired); a test then
 * calls mf_sim_wdt_reset(), which is the reset of the board: the next start reads "watchdog" as its cause and finds the retained record as the supervisor
 * left it. The application is started again by the test (reboot()), as the board's own reset would start it. Nothing else of the chip is modelled.
 */
#include <string.h>

#include <zephyr/kernel.h>

#include "mf_safe.h"
#include "mf_watchdog.h"
#include "mf_zephyr.h"

static bool started;
static uint32_t timeout_ms;
static int64_t last_feed;
static unsigned int feeds;
static mf_reset_t next_cause;
static uint8_t retained_ram[MF_WD_RET_LEN];
static uint8_t crash_ram[MF_CRASH_RET_LEN];
static uint32_t crash_image;
static unsigned int restarts;

static uint8_t *crash_bytes(void *ctx)
{
	ARG_UNUSED(ctx);
	return crash_ram;
}

/* What the chip's own restart does, as far as a test can see: it is counted, and the test then starts the application again (reboot()). The next cause is a software reset. */
static int64_t restart_at;

int64_t mf_sim_restart_at(void)
{
	return restart_at;
}

static void restart_chip(void *ctx)
{
	ARG_UNUSED(ctx);
	restarts++;
	restart_at = k_uptime_get();
	next_cause = MF_RESET_SOFTWARE;
	started = false;
}

void mf_port_crash_set_image(uint32_t image)
{
	crash_image = image;
}

/* The threads by task, as on a board (ports/zephyr/mf_wd_audio.c): a test then sees a fault named for the thread that ran it. */
static uintptr_t task_ids[MF_TASKS];

void mf_port_task_set(uint8_t task, const void *thread)
{
	if (task < MF_TASKS) {
		task_ids[task] = (uintptr_t)thread;
	}
}

const uintptr_t *mf_port_task_ids(void)
{
	return task_ids;
}

/* The fatal error handler of a board, in a test: the fault is noted and the next start reads a software reset (the handler restarts the chip). */
void mf_port_crash_fault(uint32_t pc)
{
	mf_crash_t r;

	if (crash_image == 0) {
		return;
	}
	(void)mf_safe_ret_load(crash_ram, crash_image, &r);
	mf_safe_announce(&r, MF_CRASH_FAULT, mf_safe_task(task_ids, (uintptr_t)k_current_get(), k_is_in_isr()), 0, pc, (uint64_t)k_uptime_get());
	mf_crash_encode(&r, crash_ram);
	next_cause = MF_RESET_SOFTWARE;
	started = false;
}

unsigned int mf_sim_restarts(void)
{
	return restarts;
}

static unsigned int kv_stage;

/* The settings and the keys are opened in the step that the note names: a hang there is reported as that step, so the start leaves out the right part. */
void mf_sim_before_kv(void)
{
	mf_crash_t r;

	(void)mf_safe_ret_load(crash_ram, crash_image, &r);
	kv_stage = r.stage;
}

unsigned int mf_sim_kv_stage(void)
{
	return kv_stage;
}

static int wdt_start(void *ctx, uint32_t timeout)
{
	ARG_UNUSED(ctx);
	started = true;
	timeout_ms = timeout;
	last_feed = k_uptime_get();
	return 0;
}

static void wdt_feed(void *ctx)
{
	ARG_UNUSED(ctx);
	last_feed = k_uptime_get();
	feeds++;
}

static mf_reset_t wdt_cause(void *ctx)
{
	mf_reset_t c = next_cause;

	ARG_UNUSED(ctx);
	next_cause = MF_RESET_NONE;                    /* read once, as the chip's bits are cleared */
	return c;
}

static uint8_t *wdt_retained(void *ctx)
{
	ARG_UNUSED(ctx);
	return retained_ram;
}

void mf_port_wdt_init(mf_wdt_t *w)
{
	memset(w, 0, sizeof(*w));
	w->supported = IS_ENABLED(CONFIG_MF_WATCHDOG);
	w->start = wdt_start;
	w->feed = wdt_feed;
	w->cause = wdt_cause;
	w->retained = wdt_retained;
	w->retained_crash = crash_bytes;
	w->restart = restart_chip;
	started = false;
}

bool mf_sim_wdt_expired(void)
{
	return started && k_uptime_get() - last_feed >= (int64_t)timeout_ms;
}

unsigned int mf_sim_wdt_feeds(void)
{
	return feeds;
}

uint32_t mf_sim_wdt_timeout_ms(void)
{
	return started ? timeout_ms : 0;
}

void mf_sim_wdt_reset(void)
{
	next_cause = mf_sim_wdt_expired() ? MF_RESET_WATCHDOG : MF_RESET_SOFTWARE;
	started = false;
}

void mf_sim_wdt_set_cause(mf_reset_t cause)
{
	next_cause = cause;
}

void mf_sim_wdt_clear_retained(void)
{
	memset(retained_ram, 0xA5, sizeof(retained_ram));       /* what RAM holds after a power up: anything */
	memset(crash_ram, 0xA5, sizeof(crash_ram));
	restarts = 0;
}

/* The microphone reader's liveness (the reader is a thread on a board; here a test says what it does). */
static bool audio_expected;
static bool audio_hung;
static uint32_t audio_hung_at;

bool mf_port_wd_audio(uint32_t *seen_ms)
{
	*seen_ms = audio_hung ? audio_hung_at : k_uptime_get_32();
	return audio_expected;
}

void mf_sim_wd_audio(bool expected, bool hung)
{
	if (hung && !audio_hung) {
		audio_hung_at = k_uptime_get_32();
	}
	audio_expected = expected;
	audio_hung = hung;
}
