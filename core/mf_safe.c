#include "mf_safe.h"

#include <string.h>

#include "mf_crc32.h"

#define MARK0 0x53u                    /* 'S' */
#define MARK1 0x4Eu                    /* 'N' */

/* Layout, 28 bytes:  0 mark  1 mark  2 run  3 total  4 reason  5 cstage  6 flags  7 stuck  8..9 up_s (little endian)  10 task  11 retries  12 stage  13 streak  14..15 reserved (0)
 *                    16..19 image  20..23 pc  24..27 CRC 32 of bytes 0 to 23 */
#define CRC_AT 24

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void mf_crash_encode(const mf_crash_t *r, uint8_t out[MF_CRASH_RET_LEN])
{
    /* The check is written last, so a copy that is cut short leaves the old check over new bytes: it does not match */
    memset(out, 0, MF_CRASH_RET_LEN);
    out[0] = MARK0;
    out[1] = MARK1;
    out[2] = r->run;
    out[3] = r->total;
    out[4] = r->reason;
    out[5] = r->cstage;
    out[6] = r->flags;
    out[7] = r->stuck;
    out[8] = (uint8_t)r->up_s;
    out[9] = (uint8_t)(r->up_s >> 8);
    out[10] = r->task;
    out[11] = r->retries;
    out[12] = r->stage;
    out[13] = r->streak;
    put32(out + 16, r->image);
    put32(out + 20, r->pc);
    put32(out + CRC_AT, mf_crc32(0, out, CRC_AT));
}

bool mf_crash_decode(const uint8_t in[MF_CRASH_RET_LEN], mf_crash_t *out)
{
    if (in[0] != MARK0 || in[1] != MARK1 || in[14] != 0 || in[15] != 0 || get32(in + CRC_AT) != mf_crc32(0, in, CRC_AT)) {
        return false;
    }
    if (in[4] >= MF_CRASH_REASONS || in[5] >= MF_STAGES || in[12] >= MF_STAGES || in[10] >= MF_TASKS || (in[6] & ~(MF_CRASH_F_ANNOUNCED | MF_CRASH_F_STARTING)) != 0 || get32(in + 16) == 0) {
        return false;
    }
    out->run = in[2];
    out->total = in[3];
    out->reason = in[4];
    out->cstage = in[5];
    out->flags = in[6];
    out->stuck = in[7];
    out->up_s = (uint16_t)(in[8] | (in[9] << 8));
    out->task = in[10];
    out->retries = in[11];
    out->stage = in[12];
    out->streak = in[13];
    out->image = get32(in + 16);
    out->pc = get32(in + 20);
    return true;
}

bool mf_safe_ret_load(const uint8_t *ram, uint32_t image, mf_crash_t *r)
{
    if (ram != NULL && mf_crash_decode(ram, r) && r->image == image) {
        return true;
    }
    memset(r, 0, sizeof(*r));
    r->image = image;
    return false;
}

static uint8_t sat_inc(uint8_t v)
{
    return v < 255u ? (uint8_t)(v + 1u) : 255u;
}

bool mf_safe_cause_clears(mf_reset_t cause)
{
    return cause == MF_RESET_POWER || cause == MF_RESET_WAKE || cause == MF_RESET_BROWNOUT || cause == MF_RESET_PIN;
}

uint8_t mf_safe_skip(mf_boot_mode_t mode, uint8_t cstage)
{
    uint8_t skip = 0;

    if (mode == MF_BOOT_FULL) {
        return 0;
    }
    switch (cstage) {
    case MF_STAGE_STORAGE:
        skip = MF_SKIP_STORAGE_INIT | MF_SKIP_MOUNT;
        break;
    case MF_STAGE_MOUNT:
        skip = MF_SKIP_MOUNT;
        break;
    case MF_STAGE_AUDIO:
    case MF_STAGE_ENCODER:
    case MF_STAGE_MIC_ON:
        skip = MF_SKIP_AUDIO;
        break;
    default:
        break;
    }
    if (mode == MF_BOOT_SAFE) {
        skip |= MF_SKIP_AUDIO | MF_SKIP_MOUNT;        /* safe mode starts neither the sound nor the card, whatever failed */
    }
    return skip;
}

void mf_safe_boot(mf_reset_t cause, const uint8_t *ret, uint32_t image, mf_safe_boot_t *out)
{
    mf_safe_boot_cell(cause, ret, image, -1, out);
}

void mf_safe_set_stage(mf_crash_t *r, mf_stage_t stage)
{
    r->stage = (uint8_t)stage;
    if (stage == MF_STAGE_RUN) {
        r->flags = (uint8_t)(r->flags & ~MF_CRASH_F_STARTING);
    }
}

void mf_safe_boot_cell(mf_reset_t cause, const uint8_t *ret, uint32_t image, int cell_mv, mf_safe_boot_t *out)
{
    mf_crash_t r;
    bool have = ret != NULL && mf_crash_decode(ret, &r) && r.image == image;
    bool unfinished = have && (r.flags & MF_CRASH_F_STARTING) != 0 && !(cell_mv >= 0 && cell_mv < MF_SAFE_LOW_CELL_MV);
    bool crash;

    memset(out, 0, sizeof(*out));
    if (!have) {
        memset(&r, 0, sizeof(r));
        r.image = image;
    }
    if (cause == MF_RESET_WATCHDOG || cause == MF_RESET_LOCKUP) {
        crash = true;
    } else if (cause == MF_RESET_SOFTWARE) {
        crash = have && (r.flags & MF_CRASH_F_ANNOUNCED) != 0;      /* a restart with no note is an update or a plain restart */
    } else if (cause == MF_RESET_NONE || cause == MF_RESET_OTHER) {
        crash = have && ((r.flags & MF_CRASH_F_ANNOUNCED) != 0 || unfinished);     /* a cleared cause does not hide a note, nor a start that did not finish */
    } else {
        crash = false;
        r.run = 0;                                                  /* a power on, a wake, a flat battery and the reset pin all start a new count */
        r.retries = 0;
        r.streak = 0;
    }
    if (crash) {
        bool noted = have && (r.flags & MF_CRASH_F_ANNOUNCED) != 0 && cause != MF_RESET_LOCKUP;

        if (!noted) {                                               /* the chip says crash and the note does not: what is known is the stage that the start had reached */
            r.cstage = have ? r.stage : MF_STAGE_NONE;
            r.reason = cause == MF_RESET_LOCKUP ? MF_CRASH_LOCKUP : MF_CRASH_WATCHDOG;
            r.stuck = 0;
            r.up_s = 0;
            r.task = MF_TASK_NONE;
            r.pc = 0;
        }
        r.run = sat_inc(r.run);
        r.total = sat_inc(r.total);
        r.streak = sat_inc(r.streak);
    }
    out->crashed = crash;
    if (r.run >= MF_SAFE_CRASHES_SAFE || r.streak >= MF_SAFE_STREAK) {
        out->mode = MF_BOOT_SAFE;
    } else if (r.run >= MF_SAFE_CRASHES_DEGRADED && mf_safe_skip(MF_BOOT_DEGRADED, r.cstage) != 0) {
        out->mode = MF_BOOT_DEGRADED;
    } else {
        out->mode = MF_BOOT_FULL;
    }
    out->skip = mf_safe_skip(out->mode, r.cstage);
    r.flags = MF_CRASH_F_STARTING;
    r.stage = MF_STAGE_EARLY;
    out->rec = r;
}

void mf_safe_announce(mf_crash_t *r, mf_crash_reason_t reason, uint8_t task, uint8_t stuck, uint32_t pc, uint64_t uptime_ms)
{
    r->reason = (uint8_t)reason;
    r->cstage = r->stage;
    r->task = task < MF_TASKS ? task : MF_TASK_OTHER;
    r->stuck = stuck;
    r->pc = pc;
    r->up_s = mf_safe_up_s(uptime_ms);
    r->flags |= MF_CRASH_F_ANNOUNCED;
}

void mf_safe_unannounce(mf_crash_t *r, const mf_crash_t *before)
{
    r->flags = (uint8_t)(r->flags & ~MF_CRASH_F_ANNOUNCED);
    if (before != NULL) {                                           /* the note of the stall goes, and the note of the crash before it comes back */
        r->reason = before->reason;
        r->cstage = before->cstage;
        r->task = before->task;
        r->stuck = before->stuck;
        r->pc = before->pc;
        r->up_s = before->up_s;
    }
}

uint8_t mf_safe_task(const uintptr_t ids[MF_TASKS], uintptr_t cur, bool in_isr)
{
    if (in_isr) {
        return MF_TASK_IRQ;
    }
    for (unsigned t = MF_TASK_APP; t <= MF_TASK_SUPERVISOR; t++) {
        if (cur != 0 && ids[t] == cur) {
            return (uint8_t)t;
        }
    }
    return MF_TASK_OTHER;
}

bool mf_safe_good(uint64_t uptime_ms, bool radio_up)
{
    return radio_up && uptime_ms >= MF_SAFE_GOOD_MS;
}

void mf_safe_mark_good(mf_crash_t *r, mf_boot_mode_t mode)
{
    r->run = 0;
    if (mode == MF_BOOT_FULL) {
        r->retries = 0;
    }
}

uint64_t mf_safe_quiet_ms(uint64_t *busy_at, bool idle, uint64_t now_ms)
{
    if (!idle || now_ms < *busy_at) {
        *busy_at = now_ms;
    }
    return now_ms - *busy_at;
}

bool mf_safe_long(uint64_t uptime_ms, bool radio_up)
{
    return radio_up && uptime_ms >= MF_SAFE_LONG_MS;
}

void mf_safe_mark_long(mf_crash_t *r, mf_boot_mode_t mode)
{
    if (mode == MF_BOOT_FULL) {
        r->streak = 0;
    }
}

bool mf_safe_retry_due(const mf_crash_t *r, mf_boot_mode_t mode, uint64_t quiet_ms, bool idle)
{
    return mode != MF_BOOT_FULL && idle && r->retries < MF_SAFE_RETRIES && quiet_ms >= MF_SAFE_RETRY_MS;
}

void mf_safe_retry(mf_crash_t *r)
{
    r->run = 0;
    r->streak = 0;                                                  /* the full start that follows is a fresh try */
    r->retries = sat_inc(r->retries);
}

void mf_safe_clear(mf_crash_t *r)
{
    r->run = 0;
    r->retries = 0;
    r->streak = 0;
    r->flags = (uint8_t)(r->flags & ~MF_CRASH_F_STARTING);          /* the hold restarts the chip in the middle of a start: that is not a hang */
}

uint16_t mf_safe_up_s(uint64_t uptime_ms)
{
    uint64_t s = uptime_ms / 1000u;

    if (s < 1u) {
        return 1u;
    }
    return s > 65535u ? 65535u : (uint16_t)s;
}

const char *mf_boot_mode_name(mf_boot_mode_t m)
{
    switch (m) {
    case MF_BOOT_DEGRADED:
        return "degraded";
    case MF_BOOT_SAFE:
        return "safe";
    case MF_BOOT_FULL:
        break;
    }
    return "full";
}

const char *mf_crash_reason_name(unsigned reason)
{
    switch (reason) {
    case MF_CRASH_WATCHDOG:
        return "watchdog";
    case MF_CRASH_FAULT:
        return "fault";
    case MF_CRASH_LOCKUP:
        return "lockup";
    default:
        return "";
    }
}

const char *mf_stage_name(unsigned stage)
{
    static const char *const names[MF_STAGES] = {"", "early", "ble", "storage", "audio", "encoder", "keys", "mount", "rules", "mic", "run"};

    return stage < MF_STAGES ? names[stage] : "";
}

const char *mf_task_name(unsigned task)
{
    static const char *const names[MF_TASKS] = {"", "app", "audio", "supervisor", "other", "irq"};

    return task < MF_TASKS ? names[task] : "";
}

const char *mf_fault_name(unsigned bit)
{
    static const char *const names[MF_FAULTS] = {"mic", "storage", "encoder"};

    return bit < MF_FAULTS ? names[bit] : "";
}
