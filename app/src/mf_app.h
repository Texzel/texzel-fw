/*
 * The application: wires a port's six interfaces into core/ and runs the device. It holds no product logic of its own.
 *
 *   - mounts the card (never formats it; a blank or foreign card waits for the owner's format_card command)
 *   - feeds each 20 ms microphone frame to the recorder with the button state
 *   - applies the advertising interval the schedule asks for, when it changes
 *   - plays the relay session: capability and status on connect, the segments on offer, commands in, notifications out
 *   - looks after the card (sync, pulled card), the battery and the charger
 *
 * mf_app_poll() does one pass and never blocks, so the same code runs on a board (mf_app_run() calls it on every wake up) and under the
 * native_sim tests, which call it with the simulated clock.
 */
#ifndef MF_APP_H
#define MF_APP_H

#include "mf_app_diag.h"
#include "mf_dev.h"
#include "mf_hal.h"
#include "mf_rec.h"
#include "mf_store.h"

typedef struct mf_app mf_app_t;

/* The application's state. Large (a few KB of scratch), so a board declares exactly one, statically. */
mf_app_t *mf_app_get(void);

/* Brings the port up (all six interfaces and the encoder), mounts the card and starts the device. Returns 0 or a negative errno. */
int mf_app_init(mf_app_t *a, const mf_capability_t *cap);

/* One pass. Collects waiting microphone frames, runs the recorder, the schedule, the card and battery upkeep and the relay session. */
void mf_app_poll(mf_app_t *a);

/* How long the application may sleep after a pass, in milliseconds, when nothing wakes it: the nearest real deadline (the card check, the
 * battery check, the next change of the advertising schedule, a segment frame the link refused). Audio, the button and the relay link
 * wake it by themselves (ports/zephyr/mf_zephyr.h, MF_WAKE_*). */
uint32_t mf_app_next_ms(mf_app_t *a);

/* The loop of an image: a pass, then sleep until a wake up or the next deadline, forever. It replaces the 5 ms poll that kept the CPU
 * out of tickless idle. The native_sim tests call mf_app_poll() themselves with the simulated clock. */
void mf_app_run(mf_app_t *a);

/* Why the loop woke, counted since start (the wake up test, and the first thing to look at when a battery drains too fast). */
typedef struct {
	uint32_t total, audio, button, ble, timer;     /* a wake up can carry several causes, so the causes may add up to more than total */
} mf_wake_stats_t;
void mf_app_wake_stats(const mf_app_t *a, mf_wake_stats_t *out);

/* One look of the watchdog supervisor (core/mf_watchdog.h): feeds the hardware watchdog when the loops are alive, withholds the feed when one is stuck.
 * An image calls it from a thread of its own every MF_WD_PERIOD_MS (main.c); the native_sim tests call it with the simulated clock. */
void mf_app_supervise(mf_app_t *a);

/* Closes whatever is open and syncs (low battery, the charger cable, a restart). */
void mf_app_shutdown(mf_app_t *a);

/* True from a relay's power_off command until the device has powered off. A board never returns from the last step; a stand in does. */
bool mf_app_powering_off(const mf_app_t *a);

/* Read access for the tests and for the status of a running image. */
const mf_hal_t *mf_app_hal(const mf_app_t *a);
mf_app_diag_t *mf_app_diag(mf_app_t *a);                /* the logging mode (app/src/mf_app_diag.h) */
mf_store_t *mf_app_store(mf_app_t *a);
mf_dev_t *mf_app_dev(mf_app_t *a);
struct mf_sec;
struct mf_sec *mf_app_sec(mf_app_t *a);                 /* the keys and the check of signed commands */
mf_mount_t mf_app_mount_result(const mf_app_t *a);
uint32_t mf_app_frames(const mf_app_t *a);              /* frames the recorder has seen */
uint32_t mf_app_events(mf_app_t *a);                    /* MF_EV_* bits seen since the last call, cleared by the call */

/* Which capability record this image carries (chosen by Kconfig MF_MODEL). */
const mf_capability_t *mf_app_model(void);

#endif /* MF_APP_H */
