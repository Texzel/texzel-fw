/* the watchdog supervisor, the reset cause and the retained record (core/mf_watchdog.h). */
#include <string.h>

#include "mf_proto.h"
#include "mf_watchdog.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

#define S(n) ((uint64_t)(n) * 1000u)

static void test_loops_that_check_in_are_fed_for_ever(void)
{
    mf_wd_t w;

    mf_wd_init(&w, 0);
    for (uint64_t t = 0; t < S(600); t += MF_WD_PERIOD_MS) {
        mf_wd_checkin(&w, MF_WD_APP, t);
        TEST_ASSERT_TRUE(mf_wd_step(&w, t).feed);
    }
    TEST_ASSERT_FALSE(w.tripped);
}

static void test_the_application_loop_that_goes_quiet_stops_the_feed_after_the_stale_time_and_not_before(void)
{
    mf_wd_t w;
    mf_wd_verdict_t v;

    mf_wd_init(&w, 0);
    mf_wd_checkin(&w, MF_WD_APP, S(50));
    TEST_ASSERT_TRUE(mf_wd_step(&w, S(50) + MF_WD_STALE_MS).feed);                 /* exactly the stale time is still alive */
    v = mf_wd_step(&w, S(50) + MF_WD_STALE_MS + 1);
    TEST_ASSERT_FALSE(v.feed);
    TEST_ASSERT_EQUAL_UINT8(1u << MF_WD_APP, v.stale);
    TEST_ASSERT_TRUE(v.first);                                                    /* the first time in this stall: the caller writes the records */
    v = mf_wd_step(&w, S(61));
    TEST_ASSERT_FALSE(v.feed);
    TEST_ASSERT_FALSE(v.first);                                                   /* and only once */
}

static void test_a_stall_that_ends_before_the_hardware_timeout_is_fed_again_and_can_trip_again_later(void)
{
    mf_wd_t w;

    mf_wd_init(&w, 0);
    TEST_ASSERT_FALSE(mf_wd_step(&w, S(12)).feed);
    mf_wd_checkin(&w, MF_WD_APP, S(13));                                          /* the loop is back */
    TEST_ASSERT_TRUE(mf_wd_step(&w, S(14)).feed);
    TEST_ASSERT_FALSE(w.tripped);
    TEST_ASSERT_TRUE(mf_wd_step(&w, S(30)).first);                                /* a new stall is a new first time */
}

static void test_the_microphone_reader_is_watched_only_while_the_microphone_runs(void)
{
    mf_wd_t w;
    mf_wd_verdict_t v;

    mf_wd_init(&w, 0);
    mf_wd_checkin(&w, MF_WD_APP, S(100));
    TEST_ASSERT_TRUE(mf_wd_step(&w, S(100)).feed);                                /* the reader never ran and is not expected: no stall */
    mf_wd_expect(&w, MF_WD_AUDIO, true, S(100));                                  /* the microphone starts: the reader has its whole time */
    mf_wd_checkin(&w, MF_WD_APP, S(105));
    TEST_ASSERT_TRUE(mf_wd_step(&w, S(105)).feed);
    mf_wd_checkin(&w, MF_WD_APP, S(111));
    v = mf_wd_step(&w, S(111));
    TEST_ASSERT_FALSE(v.feed);
    TEST_ASSERT_EQUAL_UINT8(1u << MF_WD_AUDIO, v.stale);                          /* the reader hung, the loop is fine: only the reader is named */
    mf_wd_expect(&w, MF_WD_AUDIO, false, S(112));                                 /* the microphone stopped */
    mf_wd_checkin(&w, MF_WD_APP, S(112));
    TEST_ASSERT_TRUE(mf_wd_step(&w, S(112)).feed);
}

static void test_both_loops_stuck_are_both_named_and_a_clock_that_wrapped_is_not_a_stall(void)
{
    mf_wd_t w;
    mf_wd_verdict_t v;

    mf_wd_init(&w, 0);
    mf_wd_expect(&w, MF_WD_AUDIO, true, 0);
    v = mf_wd_step(&w, S(30));
    TEST_ASSERT_EQUAL_UINT8(3, v.stale);

    mf_wd_init(&w, 0xFFFFFF00u);                                                  /* the low 32 bits of the clock wrap after 49 days */
    mf_wd_checkin(&w, MF_WD_APP, 0xFFFFFF00u + 4000u);
    TEST_ASSERT_TRUE(mf_wd_step(&w, (uint64_t)0x100000000ull + 5000u).feed);
}

static void test_a_check_in_from_a_moment_after_the_look_is_not_a_stall(void)
{
    mf_wd_t w;

    mf_wd_init(&w, 0);
    mf_wd_checkin(&w, MF_WD_APP, S(20) + 5);                                      /* another thread, a few ms after the supervisor read the clock */
    TEST_ASSERT_TRUE(mf_wd_step(&w, S(20)).feed);
}

static void test_the_retained_record_round_trips_and_garbage_is_not_a_record(void)
{
    mf_wd_ret_t in = {.stale = 3, .resets = 7}, out;
    uint8_t b[MF_WD_RET_LEN];

    mf_wd_ret_encode(&in, b);
    TEST_ASSERT_TRUE(mf_wd_ret_decode(b, &out));
    TEST_ASSERT_EQUAL_UINT8(3, out.stale);
    TEST_ASSERT_EQUAL_UINT8(7, out.resets);
    for (unsigned i = 0; i < MF_WD_RET_LEN; i++) {
        uint8_t c[MF_WD_RET_LEN];

        memcpy(c, b, sizeof(c));
        c[i] ^= 0x10;
        TEST_ASSERT_FALSE_MESSAGE(mf_wd_ret_decode(c, &out), "one damaged byte");
    }
    memset(b, 0xA5, sizeof(b));                                                   /* RAM after a power up */
    TEST_ASSERT_FALSE(mf_wd_ret_decode(b, &out));
    memset(b, 0, sizeof(b));
    TEST_ASSERT_FALSE(mf_wd_ret_decode(b, &out));
}

static void test_the_boot_reason_after_a_watchdog_reset_names_the_stuck_loops_and_counts_in_a_row(void)
{
    mf_wd_ret_t r = {.stale = 1u << MF_WD_AUDIO, .resets = 0};
    uint8_t ret[MF_WD_RET_LEN], next[MF_WD_RET_LEN];
    mf_boot_reason_t why;
    mf_wd_ret_t n;

    mf_wd_ret_encode(&r, ret);
    mf_wd_boot_reason(MF_RESET_WATCHDOG, ret, &why, next);
    TEST_ASSERT_EQUAL_INT(MF_RESET_WATCHDOG, why.reason);
    TEST_ASSERT_EQUAL_UINT8(1u << MF_WD_AUDIO, why.stuck);
    TEST_ASSERT_EQUAL_UINT8(1, why.count);
    TEST_ASSERT_TRUE(mf_wd_ret_decode(next, &n));
    TEST_ASSERT_EQUAL_UINT8(0, n.stale);                                          /* what was stuck is said once */
    TEST_ASSERT_EQUAL_UINT8(1, n.resets);                                         /* the count carries on to the next reset */

    r.stale = 1u << MF_WD_APP;
    r.resets = n.resets;
    mf_wd_ret_encode(&r, ret);
    mf_wd_boot_reason(MF_RESET_WATCHDOG, ret, &why, next);
    TEST_ASSERT_EQUAL_UINT8(2, why.count);

    mf_wd_boot_reason(MF_RESET_POWER, ret, &why, next);                           /* any other reset ends the run of them */
    TEST_ASSERT_EQUAL_INT(MF_RESET_POWER, why.reason);
    TEST_ASSERT_EQUAL_UINT8(0, why.count);
    TEST_ASSERT_EQUAL_UINT8(0, why.stuck);
    TEST_ASSERT_TRUE(mf_wd_ret_decode(next, &n));
    TEST_ASSERT_EQUAL_UINT8(0, n.resets);
}

static void test_a_watchdog_reset_with_no_record_has_no_loop_named(void)
{
    uint8_t junk[MF_WD_RET_LEN], next[MF_WD_RET_LEN];
    mf_boot_reason_t why;

    memset(junk, 0x5C, sizeof(junk));
    mf_wd_boot_reason(MF_RESET_WATCHDOG, junk, &why, next);                       /* the supervisor itself hung, or the start up did */
    TEST_ASSERT_EQUAL_INT(MF_RESET_WATCHDOG, why.reason);
    TEST_ASSERT_EQUAL_UINT8(0, why.stuck);
    TEST_ASSERT_EQUAL_UINT8(1, why.count);
    mf_wd_boot_reason(MF_RESET_WATCHDOG, NULL, &why, next);                       /* a port with no retained bytes */
    TEST_ASSERT_EQUAL_UINT8(1, why.count);
}

static void test_a_bootloader_that_cleared_the_cause_does_not_hide_a_watchdog_reset(void)
{
    mf_wd_ret_t r = {.stale = 1, .resets = 2};
    uint8_t ret[MF_WD_RET_LEN], next[MF_WD_RET_LEN];
    mf_boot_reason_t why;

    mf_wd_ret_encode(&r, ret);
    mf_wd_boot_reason(MF_RESET_NONE, ret, &why, next);
    TEST_ASSERT_EQUAL_INT(MF_RESET_WATCHDOG, why.reason);
    TEST_ASSERT_EQUAL_UINT8(3, why.count);
    mf_wd_boot_reason(MF_RESET_NONE, NULL, &why, next);                           /* no record, no cause: nothing to say */
    TEST_ASSERT_EQUAL_INT(MF_RESET_NONE, why.reason);
}

static void test_the_capability_record_carries_the_boot_reason_only_when_it_has_one(void)
{
    extern const mf_capability_t mf_cap_cv1;
    mf_capability_t c = mf_cap_cv1;
    char out[1536];

    strcpy(c.device_id, "cv1-0001");
    strcpy(c.fw_version, "4.0.0");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NULL(strstr(out, "boot_reason"));

    strcpy(c.boot_cause, "power");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"board\":\"omi_cv1\",\"boot_reason\":{\"cause\":\"power\"},\"buttons\""));

    strcpy(c.boot_cause, "watchdog");
    c.boot_stuck = 3;
    c.boot_count = 2;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"boot_reason\":{\"cause\":\"watchdog\",\"count\":2,\"stuck\":[\"app\",\"audio\"]},"));
}

static void test_the_names_of_the_causes_and_of_the_loops(void)
{
    TEST_ASSERT_EQUAL_STRING("watchdog", mf_reset_name(MF_RESET_WATCHDOG));
    TEST_ASSERT_EQUAL_STRING("", mf_reset_name(MF_RESET_NONE));
    TEST_ASSERT_EQUAL_STRING("app", mf_wd_loop_name(MF_WD_APP));
    TEST_ASSERT_EQUAL_STRING("audio", mf_wd_loop_name(MF_WD_AUDIO));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_loops_that_check_in_are_fed_for_ever);
    RUN_TEST(test_the_application_loop_that_goes_quiet_stops_the_feed_after_the_stale_time_and_not_before);
    RUN_TEST(test_a_stall_that_ends_before_the_hardware_timeout_is_fed_again_and_can_trip_again_later);
    RUN_TEST(test_the_microphone_reader_is_watched_only_while_the_microphone_runs);
    RUN_TEST(test_both_loops_stuck_are_both_named_and_a_clock_that_wrapped_is_not_a_stall);
    RUN_TEST(test_a_check_in_from_a_moment_after_the_look_is_not_a_stall);
    RUN_TEST(test_the_retained_record_round_trips_and_garbage_is_not_a_record);
    RUN_TEST(test_the_boot_reason_after_a_watchdog_reset_names_the_stuck_loops_and_counts_in_a_row);
    RUN_TEST(test_a_watchdog_reset_with_no_record_has_no_loop_named);
    RUN_TEST(test_a_bootloader_that_cleared_the_cause_does_not_hide_a_watchdog_reset);
    RUN_TEST(test_the_capability_record_carries_the_boot_reason_only_when_it_has_one);
    RUN_TEST(test_the_names_of_the_causes_and_of_the_loops);
    return UNITY_END();
}
