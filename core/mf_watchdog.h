/*
 * The watchdog supervisor (docs/watchdog.md).
 *
 * The hardware watchdog (the nRF WDT, the ESP32-S3 task watchdog) resets the chip when nobody feeds it. This file decides when to feed it. The
 * loops that must keep running each say so (a check in), and the supervisor, which is a thread of its own in the port, looks at them every
 * MF_WD_PERIOD_MS. It feeds the hardware only when every loop that is expected to run has checked in lately. A hung loop therefore stops the
 * feeding, and the chip resets about MF_WD_TIMEOUT_MS later.
 *
 *   MF_WD_APP    the application loop (mf_app_run): it wakes at least every two seconds, and checks in at the end of each pass.
 *   MF_WD_AUDIO  the microphone reader thread: it is expected only while the microphone runs, and then it returns at least every 100 ms.
 *
 * What a reset means:
 *   a reset       There is no trial boot and no revert (the bootloaders that the boards ship with swap nothing).
 *                 The reset restarts the same image. The supervisor writes which loop was stuck into a few bytes of RAM that survive the reset
 *                (the "retained record"). The next start reads the reset cause from the chip and that record, and puts both in the capability record
 *                ("boot_reason": cause, the loops that were stuck, how many watchdog resets in a row).
 *
 * A stall that ends before the hardware timeout is not a reset: the supervisor feeds again as soon as every loop is back. Plain C, no platform
 * header. The caller owns the clock.
 */
#ifndef MF_WATCHDOG_H
#define MF_WATCHDOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mf_hal.h"

#define MF_WD_APP 0u
#define MF_WD_AUDIO 1u
#define MF_WD_LOOPS 2u

#define MF_WD_STALE_MS 10000u          /* a loop that has not checked in for this long is stuck (an SD stall of a few seconds is not) */
#define MF_WD_PERIOD_MS 2000u          /* the supervisor looks this often */
#define MF_WD_TIMEOUT_MS 20000u        /* the hardware timeout. A hang is stale after 10 s, so the chip resets 20 to 30 s after the last good check in */

typedef struct {
    volatile uint32_t last[MF_WD_LOOPS];   /* the low 32 bits of the clock at the last check in (49 days before it wraps, and the difference is taken modulo 2^32) */
    volatile uint8_t expected;             /* mask of the loops that must be alive */
    bool tripped;                          /* the feed is being withheld (kept so that the first time is told once) */
    uint8_t stale;                         /* the loops found stuck at the last step (mask) */
    uint32_t fed, withheld;                /* counts, for the tests and the log */
} mf_wd_t;

typedef struct {
    bool feed;                             /* feed the hardware now */
    bool first;                            /* the feed is withheld for the first time in this stall: write the retained record and the update record now */
    uint8_t stale;                         /* mask of the stuck loops (bit n is loop n) */
} mf_wd_verdict_t;

/* Every loop is expected from `now`, except the audio loop, which is expected only while the microphone runs (mf_wd_expect). */
void mf_wd_init(mf_wd_t *w, uint64_t now_ms);
void mf_wd_checkin(mf_wd_t *w, unsigned loop, uint64_t now_ms);
/* Say that a loop is (or is no longer) expected to run. Turning it on counts as a check in, so a loop that has just started has its whole time. */
void mf_wd_expect(mf_wd_t *w, unsigned loop, bool on, uint64_t now_ms);
mf_wd_verdict_t mf_wd_step(mf_wd_t *w, uint64_t now_ms);

const char *mf_wd_loop_name(unsigned loop);          /* "app", "audio"; "" for a loop that does not exist */

/* ---------------------------------------------------------------- the reset cause and the retained record */

#define MF_RESET_NAME_MAX 12           /* the longest name, with its end ("brownout" is 8) */

/* The retained record is MF_WD_RET_LEN bytes of RAM that the port keeps across a reset without clearing them (a noinit variable). After a power up they hold
 * anything, so the record carries a marker and a check; a record that does not check out counts as none. */
#define MF_WD_RET_LEN 8

typedef struct {
    uint8_t stale;                         /* the loops that were stuck when the feed was first withheld (mask) */
    uint8_t resets;                        /* watchdog resets in a row (saturates at 255): any other reset cause starts again from 0 */
} mf_wd_ret_t;

void mf_wd_ret_encode(const mf_wd_ret_t *r, uint8_t out[MF_WD_RET_LEN]);
bool mf_wd_ret_decode(const uint8_t in[MF_WD_RET_LEN], mf_wd_ret_t *out);

/* What the capability record says about the start that just happened (empty `reason` when the chip would not say). */
typedef struct {
    mf_reset_t reason;
    uint8_t stuck;                         /* with MF_RESET_WATCHDOG: the loops that were stuck (mask), 0 when none was named (the supervisor itself, or a hang in start up) */
    uint8_t count;                         /* watchdog resets in a row, including this one; 0 for any other cause */
} mf_boot_reason_t;

/* `ret` is the retained bytes as the port found them (NULL: the port has none). `next` gets the bytes to put back: the count carried on, nothing stuck. */
void mf_wd_boot_reason(mf_reset_t cause, const uint8_t *ret, mf_boot_reason_t *out, uint8_t next[MF_WD_RET_LEN]);

const char *mf_reset_name(mf_reset_t r);             /* "power", "pin", "software", "watchdog", "brownout", "other"; "" for MF_RESET_NONE */

#endif /* MF_WATCHDOG_H */
