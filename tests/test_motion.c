/* the motion detector (core/mf_motion.h) on motion traces, and motion as a hint to the speech detector (mf_vad_relearn).
 *
 * The traces in tests/fixtures/motion/ are SYNTHETIC (make_motion_fixtures.py): no recording of a worn device exists yet. The replay code reads
 * any file of the same format, so a real recording is one more line here. Nothing proves the thresholds on a real LSM6DS3TR-C: that waits on
 * hardware (boards/xiao_sense/README.md, "Motion sensor").
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audiogen.h"
#include "mf_motion.h"
#include "mf_vad.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

typedef struct {
    uint32_t starts;
    uint64_t first_start_ms;
    uint64_t last_moving_ms;
    uint64_t length_ms;
    bool moving_at_end;
} replay_t;

/* Replays a CSV of t_ms,x_mg,y_mg,z_mg; `at_ms` receives every row's time and the verdict, for the tests that look inside a trace. */
static replay_t replay(const char *name, mf_motion_t *m, bool (*probe)(uint64_t t_ms, bool moving, void *ctx), void *ctx)
{
    char path[512];
    char line[128];
    replay_t r = {0};
    FILE *f;

    snprintf(path, sizeof(path), "%s/motion/%s", MF_FIXTURE_DIR, name);
    f = fopen(path, "r");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), f));         /* the header */
    while (fgets(line, sizeof(line), f)) {
        long t, x, y, z;

        TEST_ASSERT_EQUAL_INT(4, sscanf(line, "%ld,%ld,%ld,%ld", &t, &x, &y, &z));
        if (mf_motion_sample(m, (int)x, (int)y, (int)z, (uint64_t)t)) {
            if (r.starts == 0) {
                r.first_start_ms = (uint64_t)t;
            }
            r.starts++;
        }
        if (mf_motion_moving(m, (uint64_t)t)) {
            r.last_moving_ms = (uint64_t)t;
        }
        r.length_ms = (uint64_t)t;
        if (probe && !probe((uint64_t)t, mf_motion_moving(m, (uint64_t)t), ctx)) {
            break;
        }
    }
    r.moving_at_end = mf_motion_moving(m, r.length_ms);
    fclose(f);
    return r;
}

static void test_a_still_board_with_sensor_noise_never_starts(void)
{
    mf_motion_t m;
    replay_t r;

    mf_motion_init(&m, NULL);
    r = replay("still.csv", &m, NULL, NULL);
    TEST_ASSERT_EQUAL_UINT32(0, r.starts);
    TEST_ASSERT_FALSE(r.moving_at_end);
}

static void test_walking_starts_once_within_a_second_and_stops_a_few_seconds_after(void)
{
    mf_motion_t m;
    replay_t r;

    mf_motion_init(&m, NULL);
    r = replay("walk.csv", &m, NULL, NULL);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, r.starts, "one start for one walk, not one per step");
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(15000, r.first_start_ms);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64_MESSAGE(16000, r.first_start_ms, "within a second of the first step");
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64_MESSAGE(34500, r.last_moving_ms, "still moving at the end of the walk (35 s)");
    TEST_ASSERT_LESS_OR_EQUAL_UINT64_MESSAGE(35000 + 5000, r.last_moving_ms, "the hold ends within 5 s of the last step");
    TEST_ASSERT_FALSE(r.moving_at_end);
}

static void test_being_picked_up_starts_once_and_the_new_attitude_does_not_keep_it_going(void)
{
    mf_motion_t m;
    replay_t r;

    mf_motion_init(&m, NULL);
    r = replay("pickup.csv", &m, NULL, NULL);
    TEST_ASSERT_EQUAL_UINT32(1, r.starts);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(4000, r.first_start_ms);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(5500, r.first_start_ms);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64_MESSAGE(5500 + 6000, r.last_moving_ms, "gravity in a new direction is not movement");
    TEST_ASSERT_FALSE(r.moving_at_end);
}

static void test_one_knock_is_not_movement(void)
{
    mf_motion_t m;

    mf_motion_init(&m, NULL);
    TEST_ASSERT_EQUAL_UINT32(0, replay("knock.csv", &m, NULL, NULL).starts);
}

static void test_a_slow_tilt_is_not_movement(void)
{
    mf_motion_t m;

    mf_motion_init(&m, NULL);
    TEST_ASSERT_EQUAL_UINT32(0, replay("slow_tilt.csv", &m, NULL, NULL).starts);
}

static void test_a_hardware_wake_event_starts_movement_and_holds_it(void)
{
    mf_motion_t m;

    mf_motion_init(&m, NULL);
    TEST_ASSERT_TRUE(mf_motion_wake(&m, 1000));
    TEST_ASSERT_TRUE(mf_motion_moving(&m, 1000));
    TEST_ASSERT_FALSE_MESSAGE(mf_motion_wake(&m, 2000), "a second event while moving is the same movement");
    TEST_ASSERT_TRUE(mf_motion_moving(&m, 2000 + 2900));
    TEST_ASSERT_FALSE(mf_motion_moving(&m, 2000 + 3100));
    TEST_ASSERT_TRUE_MESSAGE(mf_motion_wake(&m, 20000), "a new movement after the hold");
    TEST_ASSERT_EQUAL_UINT32(2, mf_motion_starts(&m));
}

/* ---------------------------------------------------------------- motion as a hint to the speech detector */

/* frames after the move for the background estimate to come within 3 dB of the new place's level */
static int frames_to_learn(bool hint)
{
    ag_seg_t s[] = {{AG_QUIET, 20, -62, 0}, {AG_STREET, 40, -38, 0}};
    mf_vad_t v;
    ag_t g;
    int16_t pcm[MF_FRAME_SAMPLES];
    mf_vad_out_t o;
    uint64_t step_frame = 20 * MF_VAD_FPS, f = 0;
    float mean_level = 0, seen = 0;
    float floor_at[3000], level_at[3000];
    int learned = -1;

    mf_vad_init(&v);
    TEST_ASSERT_TRUE(ag_init(&g, s, 2, 4242));
    while (ag_next(&g, pcm) && f < 3000) {
        if (hint && f == step_frame) {
            mf_vad_relearn(&v);
        }
        mf_vad_frame(&v, pcm, 9, 10, &o);
        floor_at[f] = o.floor_db;
        level_at[f] = o.level_db;
        f++;
    }
    ag_free(&g);
    for (uint64_t i = f - 5 * MF_VAD_FPS; i < f; i++) {
        mean_level += level_at[i];
        seen += 1;
    }
    mean_level /= seen;
    for (uint64_t i = step_frame; i < f; i++) {
        if (fabsf(floor_at[i] - mean_level) <= 3.0f) {
            learned = (int)(i - step_frame);
            break;
        }
    }
    return learned;
}

static void test_motion_makes_the_background_estimate_catch_up_faster(void)
{
    int slow = frames_to_learn(false), fast = frames_to_learn(true);

    printf("background learned %d frames after the move without the hint, %d with it\n", slow, fast);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, slow);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, fast);
    TEST_ASSERT_LESS_THAN_INT_MESSAGE(slow * 2 / 3, fast, "the hint saves at least a third of the time");
    TEST_ASSERT_LESS_OR_EQUAL_INT_MESSAGE(3 * MF_VAD_FPS, fast, "and the estimate is there within 3 s");
}

static void test_the_hint_never_teaches_the_background_during_speech(void)
{
    ag_seg_t s[] = {{AG_QUIET, 10, -62, 0}, {AG_QUIET, 20, -62, -22}};
    mf_vad_t v;
    ag_t g;
    int16_t pcm[MF_FRAME_SAMPLES];
    mf_vad_out_t o;
    uint64_t f = 0;
    float floor_before = 0, floor_after_max = -200;

    mf_vad_init(&v);
    TEST_ASSERT_TRUE(ag_init(&g, s, 2, 99));
    while (ag_next(&g, pcm)) {
        if (f == 10 * MF_VAD_FPS - 1) {
            floor_before = v.floor_db;
        }
        if (f == 12 * MF_VAD_FPS) {
            mf_vad_relearn(&v);               /* picked up while talking */
        }
        mf_vad_frame(&v, pcm, 9, 10, &o);
        if (f > 12 * MF_VAD_FPS && o.active && o.floor_db > floor_after_max) {
            floor_after_max = o.floor_db;
        }
        f++;
    }
    ag_free(&g);
    TEST_ASSERT_LESS_THAN_FLOAT_MESSAGE(floor_before + 6.0f, floor_after_max, "speech is not learned as background because the wearer moved");
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_still_board_with_sensor_noise_never_starts);
    RUN_TEST(test_walking_starts_once_within_a_second_and_stops_a_few_seconds_after);
    RUN_TEST(test_being_picked_up_starts_once_and_the_new_attitude_does_not_keep_it_going);
    RUN_TEST(test_one_knock_is_not_movement);
    RUN_TEST(test_a_slow_tilt_is_not_movement);
    RUN_TEST(test_a_hardware_wake_event_starts_movement_and_holds_it);
    RUN_TEST(test_motion_makes_the_background_estimate_catch_up_faster);
    RUN_TEST(test_the_hint_never_teaches_the_background_during_speech);
    return UNITY_END();
}
