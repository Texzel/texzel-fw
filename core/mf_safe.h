/*
 * Safe mode and the crash note (docs/safe-mode.md).
 *
 * After repeated failed starts the recorder must not run the same start up again for ever. This file holds the rules, as plain C with no clock and no chip:
 *
 *   * What a crash is. A crash is a reset by the watchdog, a lockup of the core, or a reset that the fatal error handler announced in the note before it restarted
 *     the chip. A power on, a wake from the off state, a flat battery (brownout), the reset pin, an update restart and any other software restart are never a crash.
 *   * The count. `run` counts the crashes in a row. It starts again from 0 after any power on, wake, brownout or reset pin, after a new image, after a good start,
 *     and after the owner's 10 second hold at power on.
 *   * The ladder. Crashes 0 and 1: a full start. Crash 2: a degraded start that leaves out the part that failed last (the card, or the microphone and the encoder), when
 *     that part can be left out. Crash 3 and later: safe mode. Safe mode keeps Bluetooth, the keys, the signed commands, the pairings, the update door, the battery
 *     guard and a light signal, and does not start the microphone, the encoder or the card. It never mounts, formats or cleans the card.
 *   * A good start is MF_SAFE_GOOD_MS of running with the radio advertising. It sets `run` to 0.
 *   * The way out. Safe mode is never kept in flash: it is only the count in RAM that survives a reset. Every power on tries a full start. So does a good update (the
 *     image id changes), the 10 second hold at power on, and, a limited number of times (MF_SAFE_RETRIES) after MF_SAFE_RETRY_MS of quiet running, a restart that the
 *     recorder makes itself.
 *   * The note. The record is MF_CRASH_RET_LEN bytes of RAM that the port keeps across a reset, with a marker and a CRC 32. A record that was cut by a reset or a power
 *     loss while it was written does not check out and counts as none. It holds no audio, no name and no key: only the reason, the stage of the start, a task code, the
 *     uptime in seconds, the address of a fault and the counts.
 *
 * Plain C, no platform header. The caller owns the clock: it passes the time in milliseconds since the chip started, never a wall clock.
 */
#ifndef MF_SAFE_H
#define MF_SAFE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mf_hal.h"

#define MF_CRASH_RET_LEN 28

#define MF_SAFE_CRASHES_DEGRADED 2u    /* crashes in a row before the start leaves out the part that failed */
#define MF_SAFE_CRASHES_SAFE 3u        /* crashes in a row before safe mode */
#define MF_SAFE_GOOD_MS 120000u        /* running this long with the radio up is a good start */
#define MF_SAFE_RETRY_MS 1800000u      /* a safe or degraded start that has been quiet this long tries a full start again, MF_SAFE_RETRIES times at most */
#define MF_SAFE_RETRIES 3u
#define MF_SAFE_STREAK 10u             /* crashes in a row with no long good run between (MF_SAFE_LONG_MS): safe mode, even when each run passed the good start */
#define MF_SAFE_LONG_MS 1800000u       /* a whole start that runs this long with the radio up ends the streak */
#define MF_SAFE_HOLD_MS 10000u         /* the owner holds the button this long at power on: the count and the retries are cleared */
#define MF_SAFE_BLINK_MS 30000u        /* the light signal of safe mode and degraded mode */

typedef enum { MF_BOOT_FULL = 0, MF_BOOT_DEGRADED, MF_BOOT_SAFE } mf_boot_mode_t;

typedef enum { MF_CRASH_NONE = 0, MF_CRASH_WATCHDOG, MF_CRASH_FAULT, MF_CRASH_LOCKUP, MF_CRASH_REASONS } mf_crash_reason_t;

/* The steps of the start up, in order. The record keeps the last one that was entered. */
typedef enum {
    MF_STAGE_NONE = 0, MF_STAGE_EARLY, MF_STAGE_BLE, MF_STAGE_STORAGE, MF_STAGE_AUDIO, MF_STAGE_ENCODER, MF_STAGE_KEYS, MF_STAGE_MOUNT, MF_STAGE_RULES, MF_STAGE_MIC_ON,
    MF_STAGE_RUN, MF_STAGES
} mf_stage_t;

typedef enum { MF_TASK_NONE = 0, MF_TASK_APP, MF_TASK_AUDIO, MF_TASK_SUPERVISOR, MF_TASK_OTHER, MF_TASK_IRQ, MF_TASKS } mf_task_t;

/* Parts that a start leaves out */
#define MF_SKIP_STORAGE_INIT 0x01u     /* the card's port is not started: a stand in with no card takes its place */
#define MF_SKIP_MOUNT 0x02u            /* the card is never read or written, and the card poll does not run */
#define MF_SKIP_AUDIO 0x04u            /* the microphone and the encoder are not started: a stand in with no sound takes the place */

/* A part that failed to start (a start that goes on without it, and says so in the capability record) */
#define MF_FAULT_MIC 0x01u
#define MF_FAULT_STORAGE 0x02u
#define MF_FAULT_ENCODER 0x04u
#define MF_FAULTS 3

#define MF_CRASH_F_ANNOUNCED 0x01u     /* the next reset is a crash: set by the fatal error handler and by the watchdog supervisor, cleared at each start */
#define MF_CRASH_F_STARTING 0x02u      /* a start is under way: set at the start, cleared at the step `run`. Still set at the next start, the last one did not finish */

#define MF_SAFE_LOW_CELL_MV 3600       /* a cell that reads less than this at the start may be the reason for a reset in the middle of the last one (5 % is 3500, 25 % is 3700) */

typedef struct {
    uint32_t image;                    /* the id of the image that wrote it (never 0): a new image starts a new count */
    uint8_t run;                       /* crashes in a row (saturates at 255) */
    uint8_t total;                     /* crashes since the last power up (saturates at 255) */
    uint8_t reason;                    /* mf_crash_reason_t of the last crash, MF_CRASH_NONE when there was none */
    uint8_t cstage;                    /* mf_stage_t that the start had reached when the last crash came */
    uint8_t flags;                     /* MF_CRASH_F_* */
    uint8_t stuck;                     /* the loops that the watchdog found stuck (mask, core/mf_watchdog.h) */
    uint16_t up_s;                     /* seconds of running before the last crash (saturates at 65535), 0 when not known */
    uint8_t task;                      /* mf_task_t that was running (a fault) or stuck (the watchdog) */
    uint8_t retries;                   /* full starts tried again by the recorder itself since the last power up or hold */
    uint8_t stage;                     /* mf_stage_t that this run has reached now */
    uint8_t streak;                    /* crashes in a row since the last long good run, power on, hold, retry or new image (saturates at 255) */
    uint32_t pc;                       /* the address of a fault (0 when none or not known) */
} mf_crash_t;

void mf_crash_encode(const mf_crash_t *r, uint8_t out[MF_CRASH_RET_LEN]);
/* False for a record that has no marker, a wrong check or a reserved byte that is not 0 (RAM after a power up, or a write that was cut). */
bool mf_crash_decode(const uint8_t in[MF_CRASH_RET_LEN], mf_crash_t *out);

typedef struct {
    mf_boot_mode_t mode;
    uint8_t skip;                      /* MF_SKIP_* */
    bool crashed;                      /* this start follows a crash */
    mf_crash_t rec;                    /* the record to write now: the note of the last crash kept, `stage` MF_STAGE_EARLY, nothing announced */
} mf_safe_boot_t;

/* The decision at the start of a run. `cause` is what the chip (or the watchdog record) says about the reset that led here. `ret` is the retained bytes as the port found them
 * (NULL: the port has none). `image` is the id of the running image (never 0). A record of another image, or no valid record, is a fresh one. */
void mf_safe_boot(mf_reset_t cause, const uint8_t *ret, uint32_t image, mf_safe_boot_t *out);
/* The same, with the cell's reading in millivolts (-1: the board cannot read it). A start that did not finish (MF_CRASH_F_STARTING) counts as a crash when the chip says nothing
 * (a bootloader cleared the cause, or the chip has no bit for it), unless the cell reads below MF_SAFE_LOW_CELL_MV: a flat battery may have stopped that start, and the owner's
 * switching off is the same. An explicit cause (power, wake, brownout, pin, software) is never a hang. A board that cannot read the cell counts the hang. */
void mf_safe_boot_cell(mf_reset_t cause, const uint8_t *ret, uint32_t image, int cell_mv, mf_safe_boot_t *out);

/* The step the start has reached now. The step `run` ends the start: the mark MF_CRASH_F_STARTING goes. */
void mf_safe_set_stage(mf_crash_t *r, mf_stage_t stage);

/* The record in the retained bytes, ready to change: decoded when it checks out and belongs to `image`, otherwise a fresh one (all 0 but the image). True when it was a valid record.
 * `ram` NULL gives a fresh record. */
bool mf_safe_ret_load(const uint8_t *ram, uint32_t image, mf_crash_t *r);

/* Does a reset of this cause start a new count (a power on, a wake, a brownout, the reset pin)? */
bool mf_safe_cause_clears(mf_reset_t cause);

/* The parts to leave out for a mode, given the stage that failed last. */
uint8_t mf_safe_skip(mf_boot_mode_t mode, uint8_t cstage);

/* The next reset is a crash. Called by the fatal error handler (a fault) and by the watchdog supervisor when it first withholds the feed. */
void mf_safe_announce(mf_crash_t *r, mf_crash_reason_t reason, uint8_t task, uint8_t stuck, uint32_t pc, uint64_t uptime_ms);
/* A stall that ended before the chip was reset: the next reset is not a crash after all. `before` is the record as it was before the announcement: its note comes back (NULL:
 * the note stays as the announcement made it). */
void mf_safe_unannounce(mf_crash_t *r, const mf_crash_t *before);

/* Which task a fault came from (`task` of the record). `ids` holds, at the index of each mf_task_t, the identity of the thread that runs it (an address, 0 when it has none: the
 * port keeps it). `cur` is the thread that faulted. This needs no thread names, which cost RAM and flash on every thread. */
uint8_t mf_safe_task(const uintptr_t ids[MF_TASKS], uintptr_t cur, bool in_isr);

bool mf_safe_good(uint64_t uptime_ms, bool radio_up);
void mf_safe_mark_good(mf_crash_t *r, mf_boot_mode_t mode);      /* run to 0; the retries too, only after a good full start */
bool mf_safe_long(uint64_t uptime_ms, bool radio_up);             /* a long good run: MF_SAFE_LONG_MS with the radio up */
void mf_safe_mark_long(mf_crash_t *r, mf_boot_mode_t mode);      /* the streak to 0, only after a long good run of a whole start */
/* The time of quiet: `busy_at` is the last moment that was not idle (a phone, an update window, the pairing window and the like; it starts at 0, the start of the run). Each
 * pass calls this with `idle` and the time since the start; it returns the milliseconds that the recorder has been idle without a break. */
uint64_t mf_safe_quiet_ms(uint64_t *busy_at, bool idle, uint64_t now_ms);
/* `quiet_ms` is what mf_safe_quiet_ms gave: a retry needs MF_SAFE_RETRY_MS of quiet, counted from the last moment that was not idle, and not from the start of the run. */
bool mf_safe_retry_due(const mf_crash_t *r, mf_boot_mode_t mode, uint64_t quiet_ms, bool idle);
void mf_safe_retry(mf_crash_t *r);                                /* run to 0 and one retry used: the caller restarts the chip next */
void mf_safe_clear(mf_crash_t *r);                                /* the owner's hold: run and retries to 0 */
uint16_t mf_safe_up_s(uint64_t uptime_ms);                        /* seconds, at least 1, at most 65535 */

const char *mf_boot_mode_name(mf_boot_mode_t m);                  /* "full", "degraded", "safe" */
const char *mf_crash_reason_name(unsigned reason);                /* "watchdog", "fault", "lockup"; "" for none or a value that does not exist */
const char *mf_stage_name(unsigned stage);                        /* "early", "ble", "storage", "audio", "encoder", "keys", "mount", "rules", "mic", "run" */
const char *mf_task_name(unsigned task);                          /* "app", "audio", "supervisor", "other", "irq" */
const char *mf_fault_name(unsigned bit);                          /* the name of fault bit 0, 1, 2: "mic", "storage", "encoder" */

#endif /* MF_SAFE_H */
