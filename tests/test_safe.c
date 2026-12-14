/* safe mode and the crash note (core/mf_safe.h, docs/safe-mode.md). */
#include <stdio.h>
#include <string.h>

#include "mf_proto.h"
#include "mf_safe.h"
#include "mf_watchdog.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

#define IMG 0x1234ABCDu
#define S(n) ((uint64_t)(n) * 1000u)

static void put(const mf_crash_t *r, uint8_t out[MF_CRASH_RET_LEN])
{
    mf_crash_encode(r, out);
}

static mf_crash_t rec(uint8_t run, uint8_t cstage)
{
    mf_crash_t r = {.image = IMG, .run = run, .total = run, .reason = run ? MF_CRASH_WATCHDOG : 0, .cstage = cstage, .stage = MF_STAGE_RUN};

    return r;
}

/* One start after `cause`, from the record `r` in RAM. The record that the start writes is returned in `ram`, as a port would keep it. */
static mf_safe_boot_t start(mf_reset_t cause, const mf_crash_t *r, uint8_t ram[MF_CRASH_RET_LEN])
{
    mf_safe_boot_t b;

    if (r) {
        put(r, ram);
    }
    mf_safe_boot(cause, ram, IMG, &b);
    mf_crash_encode(&b.rec, ram);
    return b;
}

/* ------------------------------------------------------------------ the record */

static void test_the_record_round_trips_with_every_field(void)
{
    mf_crash_t a = {.image = IMG, .run = 3, .total = 9, .reason = MF_CRASH_FAULT, .cstage = MF_STAGE_MOUNT, .flags = MF_CRASH_F_ANNOUNCED, .stuck = 3, .up_s = 40000, .task = MF_TASK_AUDIO,
                    .retries = 2, .stage = MF_STAGE_RUN, .pc = 0xDEADBEEFu};
    mf_crash_t b;
    uint8_t ram[MF_CRASH_RET_LEN];

    put(&a, ram);
    TEST_ASSERT_TRUE(mf_crash_decode(ram, &b));
    TEST_ASSERT_EQUAL_MEMORY(&a, &b, sizeof(a));
    TEST_ASSERT_EQUAL_UINT(28, MF_CRASH_RET_LEN);
}

static void test_ram_after_a_power_up_is_no_record(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r;
    const uint8_t fills[] = {0x00, 0xFF, 0xA5, 0x53};

    for (size_t f = 0; f < sizeof(fills); f++) {
        memset(ram, fills[f], sizeof(ram));
        TEST_ASSERT_FALSE(mf_crash_decode(ram, &r));
    }
}

static void test_any_single_bit_that_flips_makes_the_record_void(void)
{
    mf_crash_t a = rec(2, MF_STAGE_MOUNT);
    uint8_t ram[MF_CRASH_RET_LEN], w[MF_CRASH_RET_LEN];
    mf_crash_t r;

    put(&a, ram);
    for (size_t i = 0; i < sizeof(ram); i++) {
        for (unsigned bit = 0; bit < 8; bit++) {
            memcpy(w, ram, sizeof(w));
            w[i] = (uint8_t)(w[i] ^ (1u << bit));
            TEST_ASSERT_FALSE_MESSAGE(mf_crash_decode(w, &r), "a flipped bit must not decode");
        }
    }
}

/* Power is lost while the note is written: the bytes are old up to some point and old (or garbage) after it. It is the old record, the new one, or nothing. Never a mix. */
static void test_a_note_cut_by_a_power_loss_is_the_old_one_the_new_one_or_none(void)
{
    mf_crash_t oldr = rec(1, MF_STAGE_MOUNT), newr = rec(2, MF_STAGE_AUDIO), got;
    uint8_t o[MF_CRASH_RET_LEN], n[MF_CRASH_RET_LEN], w[MF_CRASH_RET_LEN];
    int none = 0;

    newr.reason = MF_CRASH_FAULT;
    newr.pc = 0x00012345u;
    newr.up_s = 77;
    put(&oldr, o);
    put(&newr, n);
    for (size_t k = 0; k <= MF_CRASH_RET_LEN; k++) {
        for (int garbage = 0; garbage < 2; garbage++) {
            memcpy(w, o, sizeof(w));
            memcpy(w, n, k);                                                  /* the new bytes that got in before the power went */
            if (garbage) {
                memset(w + k, 0xA5, sizeof(w) - k);                          /* what the cells hold when the write stopped halfway */
            }
            if (mf_crash_decode(w, &got)) {
                bool is_old = memcmp(&got, &oldr, sizeof(got)) == 0;
                bool is_new = memcmp(&got, &newr, sizeof(got)) == 0;

                TEST_ASSERT_TRUE_MESSAGE(is_old || is_new, "a cut write decoded to a mix");
                TEST_ASSERT_TRUE_MESSAGE(!garbage || k == 0 || k == MF_CRASH_RET_LEN || is_new, "garbage after a cut must not decode as the old record either");
            } else {
                none++;
            }
        }
    }
    TEST_ASSERT_GREATER_THAN_INT(30, none);                                    /* most cut points are void */
}

static void test_a_start_after_a_cut_note_counts_the_crash_it_can_see_and_trusts_nothing_else(void)
{
    mf_crash_t a = rec(2, MF_STAGE_MOUNT);
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_safe_boot_t b;

    put(&a, ram);
    ram[10] ^= 1;                                                              /* cut: the check does not match */
    mf_safe_boot(MF_RESET_WATCHDOG, ram, IMG, &b);
    TEST_ASSERT_TRUE(b.crashed);
    TEST_ASSERT_EQUAL_UINT8(1, b.rec.run);                                     /* a fresh count: the old 2 is not believed */
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);
    mf_safe_boot(MF_RESET_SOFTWARE, ram, IMG, &b);                             /* and a plain restart with a void note is no crash */
    TEST_ASSERT_FALSE(b.crashed);
    TEST_ASSERT_EQUAL_UINT8(0, b.rec.run);
}

static void test_a_port_with_no_retained_ram_never_counts_and_never_starts_safe(void)
{
    mf_safe_boot_t b;

    mf_safe_boot(MF_RESET_WATCHDOG, NULL, IMG, &b);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);                               /* one crash is seen, and no more */
    TEST_ASSERT_EQUAL_UINT8(1, b.rec.run);
    mf_safe_boot(MF_RESET_NONE, NULL, IMG, &b);
    TEST_ASSERT_FALSE(b.crashed);
}

/* ------------------------------------------------------------------ what is a crash */

static void test_a_power_on_a_wake_a_flat_battery_and_the_reset_pin_are_never_a_crash_even_with_a_note_in_ram(void)
{
    const mf_reset_t normal[] = {MF_RESET_POWER, MF_RESET_WAKE, MF_RESET_BROWNOUT, MF_RESET_PIN};
    uint8_t ram[MF_CRASH_RET_LEN];

    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); i++) {
        mf_crash_t r = rec(3, MF_STAGE_MOUNT);              /* in safe mode, the note announced, then the power went */
        mf_safe_boot_t b;

        r.flags = MF_CRASH_F_ANNOUNCED;
        r.retries = 2;
        b = start(normal[i], &r, ram);
        TEST_ASSERT_FALSE(b.crashed);
        TEST_ASSERT_EQUAL_UINT8(0, b.rec.run);
        TEST_ASSERT_EQUAL_UINT8(0, b.rec.retries);
        TEST_ASSERT_EQUAL_INT_MESSAGE(MF_BOOT_FULL, b.mode, "a normal start always tries the whole recorder");
        TEST_ASSERT_EQUAL_UINT8(0, b.skip);
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_STAGE_EARLY, b.rec.stage, "the stage starts again");
        TEST_ASSERT_EQUAL_UINT8(3, b.rec.total);                                   /* the note stays until the power is gone for good */
        TEST_ASSERT_EQUAL_UINT8(MF_CRASH_WATCHDOG, b.rec.reason);
    }
}

/* A bootloader may clear the reset cause before the image reads it, and a hang in the start up writes no note (the supervisor thread is not running yet). The start sets a mark and
 * the step `run` clears it: a mark that is still there means the last start did not finish. */
static mf_crash_t unfinished(uint8_t run, uint8_t stage)
{
    mf_crash_t r = rec(run, MF_STAGE_NONE);

    r.reason = MF_CRASH_NONE;
    r.stage = stage;
    r.flags = MF_CRASH_F_STARTING;
    return r;
}

static void test_a_start_that_did_not_finish_counts_when_the_chip_gives_no_cause(void)
{
    const mf_reset_t silent[] = {MF_RESET_NONE, MF_RESET_OTHER};
    uint8_t ram[MF_CRASH_RET_LEN];

    for (size_t i = 0; i < sizeof(silent) / sizeof(silent[0]); i++) {
        mf_crash_t r = unfinished(1, MF_STAGE_MOUNT);
        mf_safe_boot_t b = start(silent[i], &r, ram);

        TEST_ASSERT_TRUE(b.crashed);
        TEST_ASSERT_EQUAL_UINT8(2, b.rec.run);
        TEST_ASSERT_EQUAL_UINT8(MF_STAGE_MOUNT, b.rec.cstage);                    /* the step it hung in */
        TEST_ASSERT_EQUAL_UINT8(MF_CRASH_WATCHDOG, b.rec.reason);
        TEST_ASSERT_EQUAL_INT(MF_BOOT_DEGRADED, b.mode);
        TEST_ASSERT_TRUE_MESSAGE((b.rec.flags & MF_CRASH_F_STARTING) != 0, "and this start is marked again");
    }
}

static void test_a_start_that_did_not_finish_is_no_crash_when_the_chip_names_another_cause_or_the_cell_is_low(void)
{
    const mf_reset_t other[] = {MF_RESET_POWER, MF_RESET_WAKE, MF_RESET_BROWNOUT, MF_RESET_PIN, MF_RESET_SOFTWARE};
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = unfinished(1, MF_STAGE_MOUNT);
    mf_safe_boot_t b;

    for (size_t i = 0; i < sizeof(other) / sizeof(other[0]); i++) {
        b = start(other[i], &r, ram);
        TEST_ASSERT_FALSE_MESSAGE(b.crashed, "the chip says why it started, and it is not a hang");
    }
    put(&r, ram);
    mf_safe_boot_cell(MF_RESET_NONE, ram, IMG, MF_SAFE_LOW_CELL_MV - 1, &b);
    TEST_ASSERT_FALSE_MESSAGE(b.crashed, "a flat battery that dropped the chip in the middle of a start");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, b.rec.run, "and the count is left as it was");
    mf_safe_boot_cell(MF_RESET_NONE, ram, IMG, MF_SAFE_LOW_CELL_MV, &b);
    TEST_ASSERT_TRUE(b.crashed);
    mf_safe_boot_cell(MF_RESET_NONE, ram, IMG, -1, &b);
    TEST_ASSERT_TRUE_MESSAGE(b.crashed, "a board that cannot read the cell counts the hang");
    mf_safe_boot_cell(MF_RESET_WATCHDOG, ram, IMG, MF_SAFE_LOW_CELL_MV - 1, &b);
    TEST_ASSERT_TRUE_MESSAGE(b.crashed, "a watchdog reset is a crash whatever the cell says");
}

static void test_the_mark_is_set_at_the_start_and_cleared_at_the_run_step_and_by_the_hold(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_safe_boot_t b = start(MF_RESET_POWER, NULL, ram);
    mf_crash_t r = b.rec;

    TEST_ASSERT_TRUE((r.flags & MF_CRASH_F_STARTING) != 0);
    mf_safe_set_stage(&r, MF_STAGE_MOUNT);
    TEST_ASSERT_EQUAL_UINT8(MF_STAGE_MOUNT, r.stage);
    TEST_ASSERT_TRUE((r.flags & MF_CRASH_F_STARTING) != 0);
    mf_safe_set_stage(&r, MF_STAGE_RUN);
    TEST_ASSERT_EQUAL_UINT8(0, r.flags);
    r.flags = MF_CRASH_F_STARTING;
    mf_safe_clear(&r);                                                            /* the owner's hold restarts the chip in the middle of a start */
    TEST_ASSERT_EQUAL_UINT8(0, r.flags);
    put(&r, ram);
    TEST_ASSERT_TRUE(mf_crash_decode(ram, &r));
    ram[6] = 0x04;                                                                /* a bit that nobody sets */
    TEST_ASSERT_FALSE(mf_crash_decode(ram, &r));
}

static void test_three_starts_that_hang_in_the_mount_with_no_cause_end_in_safe_mode(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_safe_boot_t b = start(MF_RESET_POWER, NULL, ram);
    mf_crash_t cur;

    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);
    for (int i = 1; i <= 3; i++) {
        TEST_ASSERT_TRUE(mf_crash_decode(ram, &cur));
        mf_safe_set_stage(&cur, MF_STAGE_MOUNT);                                  /* the start reached the mount and hung there: no note, no cause */
        put(&cur, ram);
        b = start(MF_RESET_NONE, NULL, ram);
        TEST_ASSERT_EQUAL_INT(i == 1 ? MF_BOOT_FULL : i == 2 ? MF_BOOT_DEGRADED : MF_BOOT_SAFE, b.mode);
    }
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_MOUNT | MF_SKIP_AUDIO, b.skip);
}

static void test_an_update_restart_and_a_plain_software_restart_are_not_a_crash(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(1, MF_STAGE_RUN);
    mf_safe_boot_t b;

    b = start(MF_RESET_SOFTWARE, &r, ram);
    TEST_ASSERT_FALSE(b.crashed);
    TEST_ASSERT_EQUAL_UINT8(1, b.rec.run);                                         /* the count is neither raised nor cleared */
    b = start(MF_RESET_NONE, &r, ram);                                             /* a bootloader that cleared the cause */
    TEST_ASSERT_FALSE(b.crashed);
    b = start(MF_RESET_OTHER, &r, ram);
    TEST_ASSERT_FALSE(b.crashed);
}

static void test_a_watchdog_a_lockup_and_an_announced_fault_are_crashes(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(0, MF_STAGE_NONE);
    mf_safe_boot_t b;

    r.stage = MF_STAGE_ENCODER;
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_TRUE(b.crashed);
    TEST_ASSERT_EQUAL_UINT8(1, b.rec.run);
    TEST_ASSERT_EQUAL_UINT8(MF_CRASH_WATCHDOG, b.rec.reason);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_STAGE_ENCODER, b.rec.cstage, "the stage that the start had reached");

    r = rec(0, MF_STAGE_NONE);
    r.stage = MF_STAGE_KEYS;
    b = start(MF_RESET_LOCKUP, &r, ram);
    TEST_ASSERT_TRUE(b.crashed);
    TEST_ASSERT_EQUAL_UINT8(MF_CRASH_LOCKUP, b.rec.reason);
    TEST_ASSERT_EQUAL_UINT8(MF_STAGE_KEYS, b.rec.cstage);

    r = rec(0, MF_STAGE_NONE);
    r.stage = MF_STAGE_RUN;
    mf_safe_announce(&r, MF_CRASH_FAULT, MF_TASK_APP, 0, 0x0001A2B4u, S(12) + 400);
    b = start(MF_RESET_SOFTWARE, &r, ram);                                         /* the fatal error handler restarted the chip */
    TEST_ASSERT_TRUE(b.crashed);
    TEST_ASSERT_EQUAL_UINT8(MF_CRASH_FAULT, b.rec.reason);
    TEST_ASSERT_EQUAL_UINT32(0x0001A2B4u, b.rec.pc);
    TEST_ASSERT_EQUAL_UINT8(MF_TASK_APP, b.rec.task);
    TEST_ASSERT_EQUAL_UINT16(12, b.rec.up_s);
    TEST_ASSERT_EQUAL_UINT8(MF_STAGE_RUN, b.rec.cstage);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_CRASH_F_STARTING, b.rec.flags, "the next start is not announced, and it is marked as under way");

    r = rec(0, MF_STAGE_NONE);
    mf_safe_announce(&r, MF_CRASH_FAULT, MF_TASK_APP, 0, 0x100, S(1));
    b = start(MF_RESET_NONE, &r, ram);                                             /* a bootloader cleared the cause: the note stands in for it */
    TEST_ASSERT_TRUE(b.crashed);
}

static void test_a_stall_that_ended_is_not_a_crash_later(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(0, MF_STAGE_NONE), before = r;
    mf_safe_boot_t b;

    mf_safe_announce(&r, MF_CRASH_WATCHDOG, MF_TASK_APP, 1, 0, S(30));
    mf_safe_unannounce(&r, &before);                                               /* the loop came back before the chip ran out */
    b = start(MF_RESET_SOFTWARE, &r, ram);
    TEST_ASSERT_FALSE(b.crashed);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_CRASH_NONE, b.rec.reason, "the note of the stall is gone");

    r = rec(1, MF_STAGE_MOUNT);                                                     /* a crash before it: its note comes back */
    before = r;
    mf_safe_announce(&r, MF_CRASH_FAULT, MF_TASK_AUDIO, 2, 0x55, S(9));
    mf_safe_unannounce(&r, &before);
    TEST_ASSERT_EQUAL_UINT8(MF_CRASH_WATCHDOG, r.reason);
    TEST_ASSERT_EQUAL_UINT8(MF_STAGE_MOUNT, r.cstage);
    TEST_ASSERT_EQUAL_UINT32(0, r.pc);
    TEST_ASSERT_EQUAL_UINT8(0, r.flags);
}

static void test_the_record_in_ram_is_loaded_for_its_own_image_or_made_new(void)
{
    mf_crash_t a = rec(2, MF_STAGE_MOUNT), r;
    uint8_t ram[MF_CRASH_RET_LEN];

    put(&a, ram);
    TEST_ASSERT_TRUE(mf_safe_ret_load(ram, IMG, &r));
    TEST_ASSERT_EQUAL_UINT8(2, r.run);
    TEST_ASSERT_FALSE(mf_safe_ret_load(ram, IMG + 1, &r));                          /* another image */
    TEST_ASSERT_EQUAL_UINT32(IMG + 1, r.image);
    TEST_ASSERT_EQUAL_UINT8(0, r.run);
    TEST_ASSERT_FALSE(mf_safe_ret_load(NULL, IMG, &r));                             /* a port with no RAM for it */
    TEST_ASSERT_EQUAL_UINT8(0, r.run);
    memset(ram, 0xA5, sizeof(ram));
    TEST_ASSERT_FALSE(mf_safe_ret_load(ram, IMG, &r));
    TEST_ASSERT_EQUAL_UINT32(IMG, r.image);
}

static void test_the_chip_says_watchdog_and_the_note_names_what_was_stuck(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(0, MF_STAGE_NONE);
    mf_safe_boot_t b;

    r.stage = MF_STAGE_RUN;
    mf_safe_announce(&r, MF_CRASH_WATCHDOG, MF_TASK_AUDIO, 2, 0, S(300));
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_EQUAL_UINT8(2, b.rec.stuck);
    TEST_ASSERT_EQUAL_UINT8(MF_TASK_AUDIO, b.rec.task);
    TEST_ASSERT_EQUAL_UINT16(300, b.rec.up_s);
}

/* ------------------------------------------------------------------ the ladder, the limits, the way out */

static void test_three_crashes_in_a_row_start_safe_and_two_start_degraded_when_a_part_can_be_left_out(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(0, MF_STAGE_NONE);
    mf_safe_boot_t b;

    r.stage = MF_STAGE_MOUNT;
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);                                   /* crash 1 */
    r = b.rec;
    r.stage = MF_STAGE_MOUNT;                                                      /* it stopped in the mount again */
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_DEGRADED, b.mode);                               /* crash 2: leave the card out */
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_MOUNT, b.skip);
    r = b.rec;
    r.stage = MF_STAGE_KEYS;
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_SAFE, b.mode);                                   /* crash 3 */
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_MOUNT | MF_SKIP_AUDIO, b.skip);
    r = b.rec;
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_SAFE, b.mode);                                   /* and it stays */
}

static void test_a_second_crash_where_nothing_can_be_left_out_starts_the_whole_recorder(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(1, MF_STAGE_KEYS);
    mf_safe_boot_t b;

    r.stage = MF_STAGE_KEYS;                                                       /* the keys are never left out: security stays as it is */
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_EQUAL_UINT8(2, b.rec.run);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);
    TEST_ASSERT_EQUAL_UINT8(0, b.skip);
}

static void test_what_each_stage_leaves_out(void)
{
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_STORAGE_INIT | MF_SKIP_MOUNT, mf_safe_skip(MF_BOOT_DEGRADED, MF_STAGE_STORAGE));
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_MOUNT, mf_safe_skip(MF_BOOT_DEGRADED, MF_STAGE_MOUNT));
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_AUDIO, mf_safe_skip(MF_BOOT_DEGRADED, MF_STAGE_AUDIO));
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_AUDIO, mf_safe_skip(MF_BOOT_DEGRADED, MF_STAGE_ENCODER));
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_AUDIO, mf_safe_skip(MF_BOOT_DEGRADED, MF_STAGE_MIC_ON));
    TEST_ASSERT_EQUAL_UINT8(0, mf_safe_skip(MF_BOOT_DEGRADED, MF_STAGE_BLE));
    TEST_ASSERT_EQUAL_UINT8(0, mf_safe_skip(MF_BOOT_DEGRADED, MF_STAGE_KEYS));
    TEST_ASSERT_EQUAL_UINT8(0, mf_safe_skip(MF_BOOT_FULL, MF_STAGE_MOUNT));
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_AUDIO | MF_SKIP_MOUNT, mf_safe_skip(MF_BOOT_SAFE, MF_STAGE_RUN));
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_AUDIO | MF_SKIP_MOUNT | MF_SKIP_STORAGE_INIT, mf_safe_skip(MF_BOOT_SAFE, MF_STAGE_STORAGE));
}

static void test_the_counters_stop_at_their_limits(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(254, MF_STAGE_RUN);
    mf_safe_boot_t b;

    r.total = 254;
    b = start(MF_RESET_WATCHDOG, &r, ram);
    TEST_ASSERT_EQUAL_UINT8(255, b.rec.run);
    TEST_ASSERT_EQUAL_UINT8(255, b.rec.total);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_SAFE, b.mode);
    b = start(MF_RESET_WATCHDOG, NULL, ram);                                       /* one more: no wrap to 0 and a mode that falls back to full */
    TEST_ASSERT_EQUAL_UINT8(255, b.rec.run);
    TEST_ASSERT_EQUAL_UINT8(255, b.rec.total);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_SAFE, b.mode);
    r.retries = 255;
    mf_safe_retry(&r);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(255, r.retries, "retries stop at 255");
    TEST_ASSERT_EQUAL_UINT16(65535, mf_safe_up_s(UINT64_MAX));
    TEST_ASSERT_EQUAL_UINT16(65535, mf_safe_up_s(S(65535)));
    TEST_ASSERT_EQUAL_UINT16(65535, mf_safe_up_s(S(65536)));
    TEST_ASSERT_EQUAL_UINT16(1, mf_safe_up_s(0));
    TEST_ASSERT_EQUAL_UINT16(1, mf_safe_up_s(999));
    TEST_ASSERT_EQUAL_UINT16(2, mf_safe_up_s(2000));
}

static void test_a_new_image_starts_a_new_count_even_after_three_crashes(void)
{
    mf_crash_t r = rec(3, MF_STAGE_MOUNT);
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_safe_boot_t b;

    r.image = IMG;
    put(&r, ram);
    mf_safe_boot(MF_RESET_SOFTWARE, ram, IMG + 1, &b);                              /* the update restart: the new image has another id */
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);
    TEST_ASSERT_EQUAL_UINT8(0, b.rec.run);
    TEST_ASSERT_EQUAL_UINT8(0, b.rec.total);
    TEST_ASSERT_EQUAL_UINT8(MF_CRASH_NONE, b.rec.reason);
    TEST_ASSERT_EQUAL_UINT32(IMG + 1, b.rec.image);
    mf_safe_boot(MF_RESET_WATCHDOG, ram, IMG + 1, &b);                              /* and its own first crash is the first */
    TEST_ASSERT_EQUAL_UINT8(1, b.rec.run);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);
}

static void test_the_same_image_after_an_update_that_failed_stays_where_it_was(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_crash_t r = rec(3, MF_STAGE_MOUNT);
    mf_safe_boot_t b = start(MF_RESET_SOFTWARE, &r, ram);

    TEST_ASSERT_EQUAL_INT(MF_BOOT_SAFE, b.mode);                                    /* the old image came back: still safe, and the retries stay */
}

static void test_a_good_start_clears_the_run_and_only_a_good_full_start_clears_the_retries(void)
{
    mf_crash_t r = rec(2, MF_STAGE_MOUNT);

    r.retries = 2;
    mf_safe_mark_good(&r, MF_BOOT_SAFE);
    TEST_ASSERT_EQUAL_UINT8(0, r.run);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(2, r.retries, "a safe start that runs well must not give itself new retries");
    mf_safe_mark_good(&r, MF_BOOT_DEGRADED);
    TEST_ASSERT_EQUAL_UINT8(2, r.retries);
    mf_safe_mark_good(&r, MF_BOOT_FULL);
    TEST_ASSERT_EQUAL_UINT8(0, r.retries);
}

static void test_the_good_start_needs_the_time_and_the_radio(void)
{
    TEST_ASSERT_FALSE(mf_safe_good(0, true));                                       /* a clock that has just started */
    TEST_ASSERT_FALSE(mf_safe_good(MF_SAFE_GOOD_MS - 1, true));
    TEST_ASSERT_TRUE(mf_safe_good(MF_SAFE_GOOD_MS, true));
    TEST_ASSERT_FALSE(mf_safe_good(MF_SAFE_GOOD_MS, false));
    TEST_ASSERT_TRUE(mf_safe_good(UINT64_MAX, true));
}

static void test_the_recorder_may_try_a_full_start_again_only_a_few_times_and_only_when_idle(void)
{
    mf_crash_t r = rec(3, MF_STAGE_MOUNT);

    TEST_ASSERT_FALSE(mf_safe_retry_due(&r, MF_BOOT_FULL, MF_SAFE_RETRY_MS * 4, true));
    TEST_ASSERT_FALSE(mf_safe_retry_due(&r, MF_BOOT_SAFE, MF_SAFE_RETRY_MS - 1, true));
    TEST_ASSERT_FALSE(mf_safe_retry_due(&r, MF_BOOT_SAFE, MF_SAFE_RETRY_MS, false));      /* a phone is connected, or an update window is open */
    TEST_ASSERT_TRUE(mf_safe_retry_due(&r, MF_BOOT_SAFE, MF_SAFE_RETRY_MS, true));
    TEST_ASSERT_TRUE(mf_safe_retry_due(&r, MF_BOOT_DEGRADED, MF_SAFE_RETRY_MS, true));
    for (unsigned i = 0; i < MF_SAFE_RETRIES; i++) {
        TEST_ASSERT_TRUE(mf_safe_retry_due(&r, MF_BOOT_SAFE, MF_SAFE_RETRY_MS, true));
        mf_safe_retry(&r);
        TEST_ASSERT_EQUAL_UINT8(0, r.run);
    }
    TEST_ASSERT_FALSE_MESSAGE(mf_safe_retry_due(&r, MF_BOOT_SAFE, UINT64_MAX, true), "the retries are used up");
}

/* An image that crashes 130 seconds after each start is never at 3 crashes in a row (each good start clears the run), so the total in a row is counted too. */
static void test_ten_crashes_with_no_long_good_run_between_start_safe_mode_even_when_each_run_was_good(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_safe_boot_t b = {0};
    mf_crash_t cur;

    memset(ram, 0xA5, sizeof(ram));
    b = start(MF_RESET_POWER, NULL, ram);
    for (unsigned i = 1; i <= MF_SAFE_STREAK; i++) {
        TEST_ASSERT_TRUE(mf_crash_decode(ram, &cur));
        mf_safe_mark_good(&cur, b.mode);                                          /* it ran 130 s with the radio up: a good start ... */
        TEST_ASSERT_EQUAL_UINT8(0, cur.run);
        cur.stage = MF_STAGE_RUN;
        put(&cur, ram);
        b = start(MF_RESET_WATCHDOG, NULL, ram);                                  /* ... and then the watchdog */
        TEST_ASSERT_EQUAL_UINT8(i, b.rec.streak);
        TEST_ASSERT_EQUAL_INT_MESSAGE(i < MF_SAFE_STREAK ? MF_BOOT_FULL : MF_BOOT_SAFE, b.mode, "safe mode at the tenth crash, and not before");
    }
    TEST_ASSERT_EQUAL_UINT8(MF_SKIP_AUDIO | MF_SKIP_MOUNT, b.skip & (MF_SKIP_AUDIO | MF_SKIP_MOUNT));
}

static void test_a_long_good_run_a_power_on_a_retry_a_hold_and_a_new_image_end_the_total(void)
{
    mf_crash_t r = rec(0, MF_STAGE_RUN);
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_safe_boot_t b;

    TEST_ASSERT_FALSE(mf_safe_long(MF_SAFE_LONG_MS - 1, true));
    TEST_ASSERT_FALSE(mf_safe_long(MF_SAFE_LONG_MS, false));
    TEST_ASSERT_TRUE(mf_safe_long(MF_SAFE_LONG_MS, true));
    r.streak = 9;
    mf_safe_mark_long(&r, MF_BOOT_SAFE);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(9, r.streak, "only a whole start that runs well counts");
    mf_safe_mark_long(&r, MF_BOOT_DEGRADED);
    TEST_ASSERT_EQUAL_UINT8(9, r.streak);
    mf_safe_mark_long(&r, MF_BOOT_FULL);
    TEST_ASSERT_EQUAL_UINT8(0, r.streak);

    r.streak = 9;
    mf_safe_retry(&r);
    TEST_ASSERT_EQUAL_UINT8(0, r.streak);
    r.streak = 9;
    mf_safe_clear(&r);
    TEST_ASSERT_EQUAL_UINT8(0, r.streak);
    r.streak = 12;
    r.reason = MF_CRASH_WATCHDOG;
    b = start(MF_RESET_POWER, &r, ram);
    TEST_ASSERT_EQUAL_UINT8(0, b.rec.streak);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);
    mf_safe_boot(MF_RESET_WATCHDOG, ram, IMG + 1, &b);                            /* another image */
    TEST_ASSERT_EQUAL_UINT8(1, b.rec.streak);
    r.streak = 254;
    r.run = 0;
    b = start(MF_RESET_WATCHDOG, &r, ram);
    b = start(MF_RESET_WATCHDOG, NULL, ram);
    b = start(MF_RESET_WATCHDOG, NULL, ram);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(255, b.rec.streak, "it stops at 255");
}

static void test_the_quiet_time_counts_from_the_last_moment_that_was_not_idle(void)
{
    mf_crash_t r = rec(3, MF_STAGE_MOUNT);
    uint64_t busy = 0;

    TEST_ASSERT_EQUAL_UINT64(S(100), mf_safe_quiet_ms(&busy, true, S(100)));        /* a run that nobody has touched: quiet since the start */
    TEST_ASSERT_EQUAL_UINT64(0, mf_safe_quiet_ms(&busy, false, S(200)));            /* a phone connects */
    TEST_ASSERT_EQUAL_UINT64(0, mf_safe_quiet_ms(&busy, false, S(2000)));           /* and stays */
    TEST_ASSERT_EQUAL_UINT64(S(5), mf_safe_quiet_ms(&busy, true, S(2005)));         /* and leaves: the quiet time starts then */
    TEST_ASSERT_FALSE_MESSAGE(mf_safe_retry_due(&r, MF_BOOT_SAFE, mf_safe_quiet_ms(&busy, true, S(2005)), true), "the phone has just left: 2000 s of uptime is not quiet");
    TEST_ASSERT_TRUE(mf_safe_retry_due(&r, MF_BOOT_SAFE, mf_safe_quiet_ms(&busy, true, S(2000) + MF_SAFE_RETRY_MS), true));
    TEST_ASSERT_FALSE(mf_safe_retry_due(&r, MF_BOOT_SAFE, mf_safe_quiet_ms(&busy, true, S(2000) + MF_SAFE_RETRY_MS - 1), true));
    busy = S(10);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(0, mf_safe_quiet_ms(&busy, true, S(5)), "a clock that went back counts as no quiet");
}

/* The whole life of a recorder whose start up always crashes: it reaches safe mode, tries again a limited number of times, and every way out still works. */
static void test_a_crash_loop_ends_in_safe_mode_and_every_way_out_still_works(void)
{
    uint8_t ram[MF_CRASH_RET_LEN];
    mf_safe_boot_t b;
    int safe_starts = 0, retries = 0;

    memset(ram, 0xA5, sizeof(ram));                                                /* the first start of a recorder with its power just on */
    b = start(MF_RESET_POWER, NULL, ram);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, b.mode);
    for (int round = 0; round < 60; round++) {
        mf_crash_t cur;

        TEST_ASSERT_TRUE(mf_crash_decode(ram, &cur));
        if (b.mode != MF_BOOT_SAFE) {                                              /* the start up stops in the card mount, every time */
            cur.stage = MF_STAGE_MOUNT;
            put(&cur, ram);
            b = start(MF_RESET_WATCHDOG, NULL, ram);
            continue;
        }
        safe_starts++;                                                             /* safe mode runs, and runs well */
        mf_safe_mark_good(&cur, b.mode);
        if (!mf_safe_retry_due(&cur, b.mode, MF_SAFE_RETRY_MS, true)) {
            break;                                                                 /* the retries are used up: it stays in safe mode and does not restart */
        }
        mf_safe_retry(&cur);                                                       /* it restarts itself, once more */
        retries++;
        put(&cur, ram);
        b = start(MF_RESET_SOFTWARE, NULL, ram);
    }
    TEST_ASSERT_EQUAL_INT(MF_SAFE_RETRIES, retries);
    TEST_ASSERT_EQUAL_INT(MF_BOOT_SAFE, b.mode);
    TEST_ASSERT_EQUAL_INT(MF_SAFE_RETRIES + 1, safe_starts);

    /* the ways out */
    {
        uint8_t keep[MF_CRASH_RET_LEN];
        mf_safe_boot_t x;
        mf_crash_t cur;

        memcpy(keep, ram, sizeof(keep));
        mf_safe_boot(MF_RESET_POWER, keep, IMG, &x);                              /* a power on */
        TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, x.mode);
        mf_safe_boot(MF_RESET_WAKE, keep, IMG, &x);                               /* a wake from the off state */
        TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, x.mode);
        mf_safe_boot(MF_RESET_SOFTWARE, keep, IMG + 7, &x);                       /* a good update */
        TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, x.mode);
        TEST_ASSERT_TRUE(mf_crash_decode(keep, &cur));
        mf_safe_clear(&cur);                                                      /* the owner's hold at power on */
        put(&cur, keep);
        mf_safe_boot(MF_RESET_SOFTWARE, keep, IMG, &x);
        TEST_ASSERT_EQUAL_INT(MF_BOOT_FULL, x.mode);
        TEST_ASSERT_EQUAL_UINT8(0, x.rec.retries);
    }
}

static void test_a_clock_that_has_not_started_gives_no_note_a_time_it_cannot_know(void)
{
    mf_crash_t r = rec(0, MF_STAGE_NONE);
    mf_safe_boot_t b;
    uint8_t ram[MF_CRASH_RET_LEN];

    r.stage = MF_STAGE_EARLY;
    mf_safe_announce(&r, MF_CRASH_FAULT, MF_TASK_OTHER, 0, 0, 0);                  /* a fault before the first tick: up_s is the least a note can say, not a wall time */
    TEST_ASSERT_EQUAL_UINT16(1, r.up_s);
    b = start(MF_RESET_SOFTWARE, &r, ram);
    TEST_ASSERT_TRUE(b.crashed);
    TEST_ASSERT_EQUAL_UINT16(1, b.rec.up_s);
}

/* ------------------------------------------------------------------ names and the capability record */

static void test_a_fault_is_named_for_the_thread_that_ran_it_without_thread_names(void)
{
    uintptr_t ids[MF_TASKS] = {0};

    ids[MF_TASK_APP] = 0x20001000u;
    ids[MF_TASK_AUDIO] = 0x20002000u;
    ids[MF_TASK_SUPERVISOR] = 0x20003000u;
    TEST_ASSERT_EQUAL_UINT8(MF_TASK_APP, mf_safe_task(ids, 0x20001000u, false));
    TEST_ASSERT_EQUAL_UINT8(MF_TASK_AUDIO, mf_safe_task(ids, 0x20002000u, false));
    TEST_ASSERT_EQUAL_UINT8(MF_TASK_SUPERVISOR, mf_safe_task(ids, 0x20003000u, false));
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_TASK_OTHER, mf_safe_task(ids, 0x20009000u, false), "a thread that nobody registered (Bluetooth, the system work queue)");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_TASK_IRQ, mf_safe_task(ids, 0x20001000u, true), "an interrupt is not the thread it interrupted");
    ids[MF_TASK_AUDIO] = 0;                                                       /* no microphone reader on this board: a thread with no address is not it */
    TEST_ASSERT_EQUAL_UINT8(MF_TASK_OTHER, mf_safe_task(ids, 0, false));
}

static void test_the_names_are_the_ones_the_wire_uses(void)
{
    TEST_ASSERT_EQUAL_STRING("full", mf_boot_mode_name(MF_BOOT_FULL));
    TEST_ASSERT_EQUAL_STRING("degraded", mf_boot_mode_name(MF_BOOT_DEGRADED));
    TEST_ASSERT_EQUAL_STRING("safe", mf_boot_mode_name(MF_BOOT_SAFE));
    TEST_ASSERT_EQUAL_STRING("watchdog", mf_crash_reason_name(MF_CRASH_WATCHDOG));
    TEST_ASSERT_EQUAL_STRING("fault", mf_crash_reason_name(MF_CRASH_FAULT));
    TEST_ASSERT_EQUAL_STRING("lockup", mf_crash_reason_name(MF_CRASH_LOCKUP));
    TEST_ASSERT_EQUAL_STRING("", mf_crash_reason_name(0));
    TEST_ASSERT_EQUAL_STRING("", mf_crash_reason_name(99));
    TEST_ASSERT_EQUAL_STRING("mount", mf_stage_name(MF_STAGE_MOUNT));
    TEST_ASSERT_EQUAL_STRING("", mf_stage_name(MF_STAGES));
    TEST_ASSERT_EQUAL_STRING("audio", mf_task_name(MF_TASK_AUDIO));
    TEST_ASSERT_EQUAL_STRING("", mf_task_name(MF_TASKS));
    TEST_ASSERT_EQUAL_STRING("encoder", mf_fault_name(2));
    TEST_ASSERT_EQUAL_STRING("", mf_fault_name(3));
    TEST_ASSERT_EQUAL_STRING("other", mf_reset_name(MF_RESET_WAKE));                /* the wire is the same as before */
    TEST_ASSERT_EQUAL_STRING("other", mf_reset_name(MF_RESET_LOCKUP));
}

static mf_capability_t base_cap(void)
{
    extern const mf_capability_t mf_cap_cv1;
    mf_capability_t c = mf_cap_cv1;

    strcpy(c.device_id, "cv1-0001");
    strcpy(c.fw_version, "4.0.0");
    return c;
}

static void test_a_healthy_recorder_adds_nothing_to_the_capability_record(void)
{
    mf_capability_t c = base_cap(), d = base_cap();
    char a[2048], b[2048];

    strcpy(c.profile, "omi/cv1");
    d = c;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, a, sizeof(a)));
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&d, b, sizeof(b)));
    TEST_ASSERT_EQUAL_STRING(a, b);
    TEST_ASSERT_NULL(strstr(a, "health"));
}

static void test_a_recorder_in_trouble_reports_it_inside_clusters_where_a_server_of_the_first_protocol_already_looks(void)
{
    mf_capability_t c = base_cap();
    char out[2048];

    strcpy(c.profile, "omi/cv1");
    c.runtime_rev = 3;
    c.health.mode = MF_BOOT_SAFE;
    c.health.faults = MF_FAULT_MIC | MF_FAULT_STORAGE;
    c.health.crash_reason = MF_CRASH_FAULT;
    c.health.crash_stage = MF_STAGE_MOUNT;
    c.health.crash_task = MF_TASK_APP;
    c.health.crash_run = 3;
    c.health.crash_total = 7;
    c.health.crash_up_s = 41;
    c.health.crash_pc = 0x0001A2B4u;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"clusters\":{\"health\":{\"crash_count\":7,\"crash_pc\":\"0001a2b4\",\"crash_reason\":\"fault\",\"crash_run\":3,\"crash_stage\":\"mount\","
                                     "\"crash_task\":\"app\",\"crash_up_s\":41,\"faults\":\"mic storage\",\"mode\":\"safe\"},\"runtime\":{"));
}

static void test_the_health_entry_has_only_what_it_knows(void)
{
    mf_capability_t c = base_cap();
    char out[2048];

    c.health.faults = MF_FAULT_ENCODER;                                              /* a start that goes on without its encoder, and no profile in this build */
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"clusters\":{\"health\":{\"faults\":\"encoder\"}}"));
    TEST_ASSERT_NULL(strstr(out, "runtime"));
    memset(&c.health, 0, sizeof(c.health));
    c.health.crash_reason = MF_CRASH_WATCHDOG;
    c.health.crash_total = 1;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"health\":{\"crash_count\":1,\"crash_reason\":\"watchdog\"}"));
}

static void test_the_longest_capability_record_with_the_longest_health_entry_still_fits_its_buffer(void)
{
    mf_capability_t c = base_cap();
    char out[MF_CAP_JSON_MAX];

    memset(c.profile, 'p', 47);
    c.profile[47] = '\0';
    memset(c.profile_hash, 'a', 64);
    memset(c.image_sha256, 'b', 64);
    memset(c.fw_floor, '9', 23);
    memset(c.update, 'u', MF_UPD_MAX - 1);
    memset(c.update_version, '8', MF_FW_MAX - 1);
    strcpy(c.boot_cause, "watchdog");
    c.boot_stuck = 3;
    c.boot_count = 255;
    c.camera_present = true;
    c.camera_on = true;
    c.runtime_rev = 4294967295u;
    c.free_app = 4294967295u;
    c.health.mode = MF_BOOT_DEGRADED;
    c.health.faults = MF_FAULT_MIC | MF_FAULT_STORAGE | MF_FAULT_ENCODER;
    c.health.crash_reason = MF_CRASH_LOCKUP;
    c.health.crash_stage = MF_STAGE_ENCODER;
    c.health.crash_task = MF_TASK_SUPERVISOR;
    c.health.crash_run = 255;
    c.health.crash_total = 255;
    c.health.crash_up_s = 65535;
    c.health.crash_pc = 0xFFFFFFFFu;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    printf("longest capability record: %zu bytes\n", strlen(out));
    TEST_ASSERT_LESS_THAN(MF_CAP_JSON_MAX - 64, (int)strlen(out));          /* and room to spare */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_record_round_trips_with_every_field);
    RUN_TEST(test_ram_after_a_power_up_is_no_record);
    RUN_TEST(test_any_single_bit_that_flips_makes_the_record_void);
    RUN_TEST(test_a_note_cut_by_a_power_loss_is_the_old_one_the_new_one_or_none);
    RUN_TEST(test_a_start_after_a_cut_note_counts_the_crash_it_can_see_and_trusts_nothing_else);
    RUN_TEST(test_a_port_with_no_retained_ram_never_counts_and_never_starts_safe);
    RUN_TEST(test_a_power_on_a_wake_a_flat_battery_and_the_reset_pin_are_never_a_crash_even_with_a_note_in_ram);
    RUN_TEST(test_a_start_that_did_not_finish_counts_when_the_chip_gives_no_cause);
    RUN_TEST(test_a_start_that_did_not_finish_is_no_crash_when_the_chip_names_another_cause_or_the_cell_is_low);
    RUN_TEST(test_the_mark_is_set_at_the_start_and_cleared_at_the_run_step_and_by_the_hold);
    RUN_TEST(test_three_starts_that_hang_in_the_mount_with_no_cause_end_in_safe_mode);
    RUN_TEST(test_an_update_restart_and_a_plain_software_restart_are_not_a_crash);
    RUN_TEST(test_a_watchdog_a_lockup_and_an_announced_fault_are_crashes);
    RUN_TEST(test_a_stall_that_ended_is_not_a_crash_later);
    RUN_TEST(test_the_record_in_ram_is_loaded_for_its_own_image_or_made_new);
    RUN_TEST(test_the_chip_says_watchdog_and_the_note_names_what_was_stuck);
    RUN_TEST(test_three_crashes_in_a_row_start_safe_and_two_start_degraded_when_a_part_can_be_left_out);
    RUN_TEST(test_a_second_crash_where_nothing_can_be_left_out_starts_the_whole_recorder);
    RUN_TEST(test_what_each_stage_leaves_out);
    RUN_TEST(test_the_counters_stop_at_their_limits);
    RUN_TEST(test_a_new_image_starts_a_new_count_even_after_three_crashes);
    RUN_TEST(test_the_same_image_after_an_update_that_failed_stays_where_it_was);
    RUN_TEST(test_a_good_start_clears_the_run_and_only_a_good_full_start_clears_the_retries);
    RUN_TEST(test_the_good_start_needs_the_time_and_the_radio);
    RUN_TEST(test_the_recorder_may_try_a_full_start_again_only_a_few_times_and_only_when_idle);
    RUN_TEST(test_the_quiet_time_counts_from_the_last_moment_that_was_not_idle);
    RUN_TEST(test_ten_crashes_with_no_long_good_run_between_start_safe_mode_even_when_each_run_was_good);
    RUN_TEST(test_a_long_good_run_a_power_on_a_retry_a_hold_and_a_new_image_end_the_total);
    RUN_TEST(test_a_crash_loop_ends_in_safe_mode_and_every_way_out_still_works);
    RUN_TEST(test_a_clock_that_has_not_started_gives_no_note_a_time_it_cannot_know);
    RUN_TEST(test_a_fault_is_named_for_the_thread_that_ran_it_without_thread_names);
    RUN_TEST(test_the_names_are_the_ones_the_wire_uses);
    RUN_TEST(test_a_healthy_recorder_adds_nothing_to_the_capability_record);
    RUN_TEST(test_a_recorder_in_trouble_reports_it_inside_clusters_where_a_server_of_the_first_protocol_already_looks);
    RUN_TEST(test_the_health_entry_has_only_what_it_knows);
    RUN_TEST(test_the_longest_capability_record_with_the_longest_health_entry_still_fits_its_buffer);
    return UNITY_END();
}
