/*
 * The microphone reader thread's side of the watchdog supervisor (core/mf_watchdog.h, MF_WD_AUDIO).
 *
 * The reader (mf_audio_dmic.c) says when the microphone starts and stops and stamps every pass. The supervisor (app/src/mf_app.c) asks. Kept in a file of its own so that
 * the microphone's test image, which builds the reader without the watchdog, links it.
 */
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include "mf_safe.h"
#include "mf_zephyr.h"

static atomic_t audio_seen;
static atomic_t audio_expected;

/* The threads of the recorder, by task, for the crash note (core/mf_safe.h). Kept here with the reader's liveness so that every image that has a reader links it. */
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

void mf_port_wd_audio_expect(bool on)
{
	atomic_set(&audio_seen, (atomic_val_t)k_uptime_get_32());
	atomic_set(&audio_expected, on ? 1 : 0);
}

void mf_port_wd_audio_alive(void)
{
	atomic_set(&audio_seen, (atomic_val_t)k_uptime_get_32());
}

bool mf_port_wd_audio(uint32_t *seen_ms)
{
	*seen_ms = (uint32_t)atomic_get(&audio_seen);
	return atomic_get(&audio_expected) != 0;
}
