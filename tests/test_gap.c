/* the gap counter of the audio path (core/mf_gap.h). The blocks are stamped as a driver's interrupt would stamp them; the count of
 * lost samples, of gaps and the longest gap must be exact for none, one and many injected gaps, with jitter and clock error. */
#include <stdlib.h>

#include "mf_gap.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

#define P MF_GAP_BLOCK_US
#define S MF_GAP_BLOCK_SAMPLES

typedef struct {
    uint32_t at, n;                     /* blocks at..at+n-1 never arrive */
} hole_t;

/* Stamps `total` blocks of a stream that starts at t0, leaving out the holes. jitter_us is the most a stamp is early or late, ppm the
 * microphone clock's error against the stamping clock. */
static void run(mf_gap_t *g, uint32_t total, const hole_t *holes, unsigned nholes, int jitter_us, int ppm, int64_t t0)
{
    uint32_t seed = 12345;

    for (uint32_t i = 0; i < total; i++) {
        bool lost = false;
        int64_t t;
        int j = 0;

        for (unsigned h = 0; h < nholes; h++) {
            lost = lost || (i >= holes[h].at && i < holes[h].at + holes[h].n);
        }
        if (lost) {
            continue;
        }
        if (jitter_us) {
            seed = seed * 1664525u + 1013904223u;
            j = (int)(seed >> 16) % (2 * jitter_us + 1) - jitter_us;
        }
        t = t0 + (int64_t)i * P + (int64_t)i * P * ppm / 1000000 + j;
        mf_gap_block(g, t);
    }
}

static void expect(const mf_gap_t *g, uint32_t lost_blocks, uint32_t gaps, uint32_t longest_blocks)
{
    mf_audio_gaps_t a;

    mf_gap_get(g, &a);
    TEST_ASSERT_EQUAL_UINT32(lost_blocks * S, a.lost_samples);
    TEST_ASSERT_EQUAL_UINT32(gaps, a.gaps);
    TEST_ASSERT_EQUAL_UINT32(longest_blocks * S, a.longest_gap_samples);
}

static void test_a_clean_stream_has_no_gaps(void)
{
    mf_gap_t g;
    mf_audio_gaps_t a;

    mf_gap_init(&g);
    run(&g, 3000, NULL, 0, 0, 0, 5000000);
    expect(&g, 0, 0, 0);
    mf_gap_get(&g, &a);
    TEST_ASSERT_EQUAL_UINT32(3000, a.blocks);
}

static void test_one_lost_block_is_counted_exactly(void)
{
    mf_gap_t g;
    const hole_t h[] = {{700, 1}};

    mf_gap_init(&g);
    run(&g, 1500, h, 1, 0, 0, 0);
    expect(&g, 1, 1, 1);
}

static void test_many_gaps_are_counted_exactly(void)
{
    mf_gap_t g;
    const hole_t h[] = {{10, 1}, {40, 3}, {41 + 40, 2}, {200, 17}, {900, 1}, {1500, 5}, {1999, 1}};     /* 30 blocks, 7 gaps, longest 17 */

    mf_gap_init(&g);
    run(&g, 2400, h, 7, 0, 0, 123456);
    expect(&g, 30, 7, 17);
}

static void test_jitter_and_clock_error_do_not_make_or_hide_gaps(void)
{
    const hole_t h[] = {{50, 1}, {300, 4}, {1200, 2}, {4000, 9}};
    mf_gap_t g;

    mf_gap_init(&g);
    run(&g, 6000, NULL, 0, 6000, 150, 0);                       /* 6 ms of jitter, 150 ppm */
    expect(&g, 0, 0, 0);
    mf_gap_init(&g);
    run(&g, 6000, h, 4, 6000, -150, 77);
    expect(&g, 16, 4, 9);
}

static void test_a_late_burst_is_not_a_loss(void)
{
    mf_gap_t g;

    mf_gap_init(&g);
    for (int i = 0; i < 100; i++) {
        mf_gap_block(&g, (int64_t)i * P);
    }
    /* the reader is held up for 3 periods and then reads the four blocks that queued, back to back */
    for (int i = 100; i < 104; i++) {
        mf_gap_block(&g, 103 * (int64_t)P + 1000 + (i - 100) * 50);
    }
    for (int i = 104; i < 200; i++) {
        mf_gap_block(&g, (int64_t)i * P);
    }
    expect(&g, 0, 0, 0);
}

static void test_a_real_gap_is_kept_when_blocks_after_it_are_on_time(void)
{
    mf_gap_t g;
    const hole_t h[] = {{100, 3}};

    mf_gap_init(&g);
    run(&g, 400, h, 1, 0, 0, 0);
    expect(&g, 3, 1, 3);
}

static void test_blocks_the_port_dropped_are_counted_and_adjacent_drops_are_one_gap(void)
{
    mf_gap_t g;

    mf_gap_init(&g);
    for (int i = 0; i < 100; i++) {
        mf_gap_block(&g, (int64_t)i * P);
        if ((i >= 10 && i < 14) || i == 50 || i == 90) {        /* the queue was full for 4 blocks, then twice for one */
            mf_gap_dropped(&g, S);
        }
    }
    expect(&g, 6, 3, 4);
}

static void test_a_short_block_loses_its_samples_and_a_gap_next_to_it_stays_separate(void)
{
    mf_gap_t g;

    mf_gap_init(&g);
    for (int i = 0; i < 20; i++) {
        mf_gap_block(&g, (int64_t)i * P);
    }
    mf_gap_block(&g, 22 * (int64_t)P);                          /* block 20 and 21: two blocks missing, then this one arrives and is dropped */
    mf_gap_dropped(&g, S);
    mf_gap_block(&g, 23 * (int64_t)P);
    expect(&g, 3, 2, 2);
}

static void test_a_stream_that_goes_quiet_is_caught_at_stop(void)
{
    mf_gap_t g;

    mf_gap_init(&g);
    for (int i = 0; i < 50; i++) {
        mf_gap_block(&g, (int64_t)i * P);
    }
    mf_gap_stop(&g, 49 * (int64_t)P + P / 2 - 1);               /* stopped right after the last block: nothing lost */
    expect(&g, 0, 0, 0);
    for (int i = 0; i < 50; i++) {
        mf_gap_block(&g, 10000000 + (int64_t)i * P);
    }
    mf_gap_stop(&g, 10000000 + 49 * (int64_t)P + 6 * P);       /* six blocks that never came before the stop */
    expect(&g, 5, 1, 5);
}

static void test_the_time_the_microphone_was_off_is_not_a_gap(void)
{
    mf_gap_t g;
    const hole_t h[] = {{30, 2}};

    mf_gap_init(&g);
    run(&g, 100, h, 1, 0, 0, 0);
    mf_gap_restart(&g);
    run(&g, 100, NULL, 0, 0, 0, 90000000000ll);                 /* an hour later */
    mf_gap_restart(&g);
    run(&g, 100, h, 1, 0, 0, 91000000000ll);
    expect(&g, 4, 2, 2);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_clean_stream_has_no_gaps);
    RUN_TEST(test_one_lost_block_is_counted_exactly);
    RUN_TEST(test_many_gaps_are_counted_exactly);
    RUN_TEST(test_jitter_and_clock_error_do_not_make_or_hide_gaps);
    RUN_TEST(test_a_late_burst_is_not_a_loss);
    RUN_TEST(test_a_real_gap_is_kept_when_blocks_after_it_are_on_time);
    RUN_TEST(test_blocks_the_port_dropped_are_counted_and_adjacent_drops_are_one_gap);
    RUN_TEST(test_a_short_block_loses_its_samples_and_a_gap_next_to_it_stays_separate);
    RUN_TEST(test_a_stream_that_goes_quiet_is_caught_at_stop);
    RUN_TEST(test_the_time_the_microphone_was_off_is_not_a_gap);
    return UNITY_END();
}
