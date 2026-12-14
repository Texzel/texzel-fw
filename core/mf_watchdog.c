#include "mf_watchdog.h"

#include <string.h>

#define RET_MARK0 0x57u                /* 'W' */
#define RET_MARK1 0x44u                /* 'D' */
#define RET_SEED 0x5Au

void mf_wd_init(mf_wd_t *w, uint64_t now_ms)
{
    memset(w, 0, sizeof(*w));
    for (unsigned i = 0; i < MF_WD_LOOPS; i++) {
        w->last[i] = (uint32_t)now_ms;
    }
    w->expected = (uint8_t)(1u << MF_WD_APP);
}

void mf_wd_checkin(mf_wd_t *w, unsigned loop, uint64_t now_ms)
{
    if (loop < MF_WD_LOOPS) {
        w->last[loop] = (uint32_t)now_ms;
    }
}

void mf_wd_expect(mf_wd_t *w, unsigned loop, bool on, uint64_t now_ms)
{
    if (loop >= MF_WD_LOOPS) {
        return;
    }
    if (on) {
        w->last[loop] = (uint32_t)now_ms;
        w->expected = (uint8_t)(w->expected | (1u << loop));
    } else {
        w->expected = (uint8_t)(w->expected & ~(1u << loop));
    }
}

mf_wd_verdict_t mf_wd_step(mf_wd_t *w, uint64_t now_ms)
{
    mf_wd_verdict_t v = {0};
    uint8_t want = w->expected;

    for (unsigned i = 0; i < MF_WD_LOOPS; i++) {
        uint32_t age = (uint32_t)now_ms - w->last[i];

        if ((want & (1u << i)) && age > MF_WD_STALE_MS && age < 0x80000000u) {      /* a check in "from the future" (another thread, a moment later) is not stale */
            v.stale = (uint8_t)(v.stale | (1u << i));
        }
    }
    w->stale = v.stale;
    if (v.stale) {
        v.first = !w->tripped;
        w->tripped = true;
        w->withheld++;
        return v;
    }
    w->tripped = false;
    w->fed++;
    v.feed = true;
    return v;
}

const char *mf_wd_loop_name(unsigned loop)
{
    switch (loop) {
    case MF_WD_APP:
        return "app";
    case MF_WD_AUDIO:
        return "audio";
    default:
        return "";
    }
}

/* ---------------------------------------------------------------- the reset cause and the retained record */

static uint8_t ret_check(uint8_t stale, uint8_t resets)
{
    return (uint8_t)(stale ^ resets ^ RET_SEED);
}

void mf_wd_ret_encode(const mf_wd_ret_t *r, uint8_t out[MF_WD_RET_LEN])
{
    memset(out, 0, MF_WD_RET_LEN);
    out[0] = RET_MARK0;
    out[1] = RET_MARK1;
    out[2] = r->stale;
    out[3] = r->resets;
    out[4] = ret_check(r->stale, r->resets);
}

bool mf_wd_ret_decode(const uint8_t in[MF_WD_RET_LEN], mf_wd_ret_t *out)
{
    if (in[0] != RET_MARK0 || in[1] != RET_MARK1 || in[4] != ret_check(in[2], in[3]) || in[5] != 0 || in[6] != 0 || in[7] != 0) {
        return false;
    }
    out->stale = in[2];
    out->resets = in[3];
    return true;
}

void mf_wd_boot_reason(mf_reset_t cause, const uint8_t *ret, mf_boot_reason_t *out, uint8_t next[MF_WD_RET_LEN])
{
    mf_wd_ret_t r = {0};
    bool have = ret != NULL && mf_wd_ret_decode(ret, &r);

    memset(out, 0, sizeof(*out));
    /* A bootloader in front of the image may clear the chip's cause bits before the image can read them. A valid retained record that names a stuck loop is
     * written only by the supervisor, right before it lets the chip run into the watchdog: it stands in for the cause the chip no longer says. */
    if (cause == MF_RESET_NONE && have && r.stale != 0) {
        cause = MF_RESET_WATCHDOG;
    }
    out->reason = cause;
    if (cause == MF_RESET_WATCHDOG) {
        out->stuck = have ? r.stale : 0;
        out->count = have ? (uint8_t)(r.resets < 255 ? r.resets + 1 : 255) : 1;
    }
    r.stale = 0;
    r.resets = out->count;                     /* a reset of any other kind starts the count again */
    mf_wd_ret_encode(&r, next);
}

const char *mf_reset_name(mf_reset_t r)
{
    switch (r) {
    case MF_RESET_POWER:
        return "power";
    case MF_RESET_PIN:
        return "pin";
    case MF_RESET_SOFTWARE:
        return "software";
    case MF_RESET_WATCHDOG:
        return "watchdog";
    case MF_RESET_BROWNOUT:
        return "brownout";
    case MF_RESET_OTHER:
    case MF_RESET_WAKE:                        /* the wire has no word for these two (core/mf_safe.h uses them): they stay "other" */
    case MF_RESET_LOCKUP:
        return "other";
    case MF_RESET_NONE:
        break;
    }
    return "";
}
