/* The sleeping microphone (core/mf_micsleep.h): the decision, on the speech detector and the shared audio generator, with a fake T5838.
 *
 * The fake wakes the WAKE pin when the level of a frame, as dB SPL (the detector's level plus the datasheet's offset), passes the threshold that
 * the machine armed it with. It plays the room while the microphone sleeps, so a sound that comes while it sleeps is lost until the wake, as on
 * the board. The levels of the generator are not calibrated sound pressures: the scenes here are chosen so that "quiet" is a background the
 * hardware can tell speech from and "loud" is one it cannot. The numbers are checked on the bench. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audiogen.h"
#include "mf_micsleep.h"
#include "mf_rec.h"
#include "mf_vad.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

#define FRAME_MS 20u
#define SEC(n) ((uint64_t)(n) * 50u)

typedef bool (*frame_fn)(uint64_t frame);

typedef struct {
    mf_ms_t ms;
    mf_vad_t vad;
    ag_t g;
    uint64_t frame;
    bool sleep_on;                   /* false: the control, a microphone that never sleeps */
    bool pin_stuck;                  /* the WAKE pin reads high whatever the room does */
    bool fail_enter;                 /* the hardware cannot be armed */
    int fail_wakes;                  /* the next n restarts fail */
    frame_fn busy, button, bang, pin;       /* pin: the WAKE pin rises in this frame, whatever the room does */
    bool edge;                       /* the pin rose while asleep */
    uint32_t delivered;              /* frames the detector heard */
    uint64_t first_active;           /* the first frame the detector went active */
    uint64_t sound_frame;            /* the frame the pin first fired */
    float floor_before;              /* the background when the hardware was last armed */
    int woke_kind_log[8];
    uint32_t pcm_after_wake_ok;
    int act_sleep, act_wake;
} W;

static float frame_db(const int16_t *pcm)
{
    double ms = 0;

    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        ms += (double)pcm[i] * pcm[i];
    }
    return (float)(10.0 * log10(ms / MF_FRAME_SAMPLES / (32768.0 * 32768.0) + 1e-10));
}

static void world_init(W *w, const ag_seg_t *segs, int n)
{
    memset(w, 0, sizeof(*w));
    TEST_ASSERT_TRUE(ag_init(&w->g, segs, n, 777));
    mf_vad_init(&w->vad);
    mf_ms_init(&w->ms, NULL, 0);
    w->sleep_on = true;
    w->first_active = UINT64_MAX;
    w->sound_frame = UINT64_MAX;
}

static void world_free(W *w)
{
    ag_free(&w->g);
}

/* One 20 ms frame of the room. Returns false at the end of the scene. */
static bool tick(W *w)
{
    int16_t pcm[MF_FRAME_SAMPLES];
    uint64_t now = w->frame * FRAME_MS;
    mf_ms_in_t in = {0};
    mf_ms_act_t act;

    if (!ag_next(&w->g, pcm)) {
        return false;
    }
    if (w->bang && w->bang(w->frame)) {
        for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
            pcm[i] = (int16_t)((i & 1u) ? 9000 : -9000);
        }
    }
    in.button = w->button ? w->button(w->frame) : false;
    in.busy = w->busy ? w->busy(w->frame) : false;
    if (w->ms.state == MF_MS_LISTEN || !w->sleep_on) {
        mf_vad_out_t vo;

        mf_vad_frame(&w->vad, pcm, 9, 10, &vo);
        w->delivered++;
        if (vo.active && w->first_active == UINT64_MAX && w->frame > SEC(30)) {
            w->first_active = w->frame;
        }
        in.busy = in.busy || vo.active;
        mf_ms_frame(&w->ms, vo.voiced, vo.active, vo.floor_db, w->vad.frames, now);
    } else if (w->ms.state == MF_MS_ASLEEP) {
        int spl10 = mf_ms_level_spl_db10(w->ms.level);

        if (w->pin_stuck || (w->pin && w->pin(w->frame)) || (frame_db(pcm) * 10.0f + (float)w->ms.cfg.spl_offset_db10) > (float)spl10) {
            w->edge = true;
            if (w->sound_frame == UINT64_MAX) {
                w->sound_frame = w->frame;
            }
        }
    }
    in.wake_pin = w->edge;
    act = w->sleep_on ? mf_ms_step(&w->ms, &in, now) : MF_MS_ACT_NONE;
    if (act == MF_MS_ACT_SLEEP) {
        w->act_sleep++;
        w->floor_before = w->vad.floor_db;
        mf_vad_resume(&w->vad);
        w->edge = false;
        mf_ms_entered(&w->ms, !w->fail_enter, w->pin_stuck, now);
    } else if (act == MF_MS_ACT_WAKE) {
        bool ok = w->fail_wakes <= 0;

        w->act_wake++;
        if (!ok) {
            w->fail_wakes--;
        }
        w->edge = false;
        mf_ms_woke(&w->ms, ok, now);
    }
    w->frame++;
    return true;
}

static void run_all(W *w)
{
    while (tick(w)) {
    }
}

/* ---------------------------------------------------------------- the rules of the machine */

static void test_the_threshold_follows_the_learned_background_and_a_loud_place_does_not_sleep(void)
{
    mf_ms_cfg_t c;

    mf_ms_cfg_default(&c);
    TEST_ASSERT_EQUAL_INT(0, mf_ms_level_for(&c, -96.0f, 0));          /* 42 dB SPL + 12: the hardware's lowest, 60 dB */
    TEST_ASSERT_EQUAL_INT(0, mf_ms_level_for(&c, -90.0f, 0));          /* 48 + 12 = 60 */
    TEST_ASSERT_EQUAL_INT(2, mf_ms_level_for(&c, -85.0f, 0));          /* 53 + 12 = 65 */
    TEST_ASSERT_EQUAL_INT(6, mf_ms_level_for(&c, -75.0f, 0));          /* 63 + 12 = 75, the highest worth having */
    TEST_ASSERT_EQUAL_INT(-1, mf_ms_level_for(&c, -74.0f, 0));         /* 76: speech no longer crosses it */
    TEST_ASSERT_EQUAL_INT(-1, mf_ms_level_for(&c, -30.0f, 0));
    TEST_ASSERT_EQUAL_INT(4, mf_ms_level_for(&c, -90.0f, 4));          /* four empty wakes raise it four steps */
    TEST_ASSERT_EQUAL_INT(660, mf_ms_level_spl_db10(0) + 60);
    TEST_ASSERT_EQUAL_INT(975, mf_ms_level_spl_db10(15));
}

static void test_a_quiet_night_sleeps_nearly_all_of_the_time(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 3600, -90, 0}};

    world_init(&w, s, 1);
    run_all(&w);
    TEST_ASSERT_EQUAL_INT(MF_MS_WHY_NONE, mf_ms_off_because(&w.ms));
    TEST_ASSERT_GREATER_THAN_UINT64(3400u * 1000u, mf_ms_asleep_ms(&w.ms, w.frame * FRAME_MS));      /* more than 94 % of the hour */
    TEST_ASSERT_EQUAL_UINT32(0, w.ms.stats.wakes_speech);
    TEST_ASSERT_GREATER_THAN_UINT32(0, w.ms.stats.wakes_other);       /* the safety wakes, every 10 minutes */
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(8, w.ms.stats.sleeps);
    world_free(&w);
}

static void test_speech_after_a_sleep_wakes_the_microphone_and_the_detector_still_knows_the_room(void)
{
    static W w, control;
    ag_seg_t s[] = {{AG_QUIET, 120, -90, 0}, {AG_QUIET, 40, -90, -62}};
    uint64_t onset;

    world_init(&w, s, 2);
    world_init(&control, s, 2);
    control.sleep_on = false;
    run_all(&w);
    run_all(&control);
    onset = ag_onset_frame(&w.g, 1);
    TEST_ASSERT_GREATER_THAN_UINT32(0, w.ms.stats.sleeps);
    TEST_ASSERT_LESS_THAN_UINT64(UINT64_MAX, w.first_active);
    TEST_ASSERT_LESS_THAN_UINT64(UINT64_MAX, control.first_active);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(onset, w.first_active);
    /* the loss: the recording starts at most half a second after the control's, which never slept (the detector needs 12 voiced frames
     * at the onset; the sleep takes the frames before the wake, which are the first syllable) */
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(control.first_active + 25u, w.first_active);
    TEST_ASSERT_EQUAL_UINT32(1, w.ms.stats.wakes_speech);
    TEST_ASSERT_EQUAL_UINT32(0, w.ms.stats.wakes_empty);
    TEST_ASSERT_EQUAL_UINT32(0, w.ms.stats.immediate);
    /* it kept what it learned: the background is the one from before the sleep, not a fresh start */
    TEST_ASSERT_FLOAT_WITHIN(6.0f, w.floor_before, w.vad.floor_db);
    TEST_ASSERT_GREATER_THAN_UINT32(500, w.vad.frames);              /* and did not start counting again: the warm up is not repeated */
    world_free(&w);
    world_free(&control);
}

static void test_a_wake_is_not_speech_by_itself(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 120, -90, 0}};
    mf_ms_in_t in = {0};
    mf_ms_cfg_t c;

    mf_ms_cfg_default(&c);
    world_init(&w, s, 1);
    run_all(&w);                                                    /* asleep by now */
    TEST_ASSERT_TRUE(mf_ms_asleep(&w.ms));
    in.wake_pin = true;
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_WAKE, mf_ms_step(&w.ms, &in, 200000u));
    mf_ms_woke(&w.ms, true, 200000u);
    TEST_ASSERT_FALSE(w.ms.win_speech);                              /* the wake gives a grace of one hold, not a voiced frame */
    in.wake_pin = false;
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_NONE, mf_ms_step(&w.ms, &in, 200000u + 14000u));
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_SLEEP, mf_ms_step(&w.ms, &in, 200000u + 15000u));
    TEST_ASSERT_EQUAL_UINT32(1, w.ms.stats.wakes_empty);             /* counted as a wake with no speech */
    TEST_ASSERT_EQUAL_UINT32(15000, w.ms.hold_ms);                    /* it slept for minutes: the sleep paid, the hold stays */
    TEST_ASSERT_EQUAL_UINT8(1, w.ms.bias);                            /* but the threshold went up a step */
    world_free(&w);
}

/* ---------------------------------------------------------------- the places */

static void test_a_loud_street_and_a_car_never_sleep_and_a_soft_street_sleeps_without_flapping(void)
{
    static W loud, car, soft;
    ag_seg_t s1[] = {{AG_STREET, 1800, -62, 0}};
    ag_seg_t s2[] = {{AG_CAR, 1800, -30, 0}};
    ag_seg_t s3[] = {{AG_STREET, 1800, -80, 0}};

    world_init(&loud, s1, 1);
    world_init(&car, s2, 1);
    world_init(&soft, s3, 1);
    run_all(&loud);
    run_all(&car);
    run_all(&soft);
    /* the detector's background is above what the hardware can tell speech from: the microphone listens all the time */
    TEST_ASSERT_EQUAL_UINT32(0, loud.ms.stats.sleeps);
    TEST_ASSERT_EQUAL_UINT32(0, car.ms.stats.sleeps);
    /* steady traffic below that: the swells stay under the threshold, so it sleeps and stays asleep */
    TEST_ASSERT_GREATER_THAN_UINT32(0, soft.ms.stats.sleeps);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(4, soft.ms.stats.sleeps);
    TEST_ASSERT_GREATER_THAN_UINT64(1500u * 1000u, mf_ms_asleep_ms(&soft.ms, soft.frame * FRAME_MS));
    world_free(&loud);
    world_free(&car);
    world_free(&soft);
}

static bool rumble_every_25_s(uint64_t f)
{
    return f > SEC(60) && (f % SEC(25)) == 0;
}

static void test_a_rumble_that_only_the_hardware_hears_backs_the_hold_off_instead_of_flapping(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 1800, -90, 0}};

    world_init(&w, s, 1);
    w.pin = rumble_every_25_s;
    run_all(&w);
    /* a sleep that is shorter than the hold it followed does not pay: the hold grows, so the tries thin out (without it: one every 25 s, 70 in all) */
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(60000, w.ms.hold_ms);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(20, w.ms.stats.sleeps);
    TEST_ASSERT_EQUAL_UINT32(0, w.ms.stats.wakes_speech);
    TEST_ASSERT_EQUAL_INT(MF_MS_WHY_NONE, mf_ms_off_because(&w.ms));
    world_free(&w);
}

static bool bang_each_minute(uint64_t f)
{
    return f > SEC(60) && (f % SEC(60)) < 2u;
}

static void test_short_bangs_wake_it_but_never_start_a_recording_and_the_threshold_rises(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 1800, -90, 0}};

    world_init(&w, s, 1);
    w.bang = bang_each_minute;
    run_all(&w);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(10, w.ms.stats.wakes_empty);
    TEST_ASSERT_EQUAL_UINT32(0, w.ms.stats.wakes_speech);
    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, w.first_active);             /* a bang is not speech: no recording */
    TEST_ASSERT_EQUAL_UINT8(w.ms.cfg.bias_max, w.ms.bias);            /* the threshold went up as far as it may */
    TEST_ASSERT_EQUAL_UINT32(15000, w.ms.hold_ms);                    /* the hold did not grow: a bang a minute is no reason to stay awake */
    TEST_ASSERT_GREATER_THAN_UINT64(900u * 1000u, mf_ms_asleep_ms(&w.ms, w.frame * FRAME_MS));      /* still asleep for more than half of the half hour */
    world_free(&w);
}

/* ---------------------------------------------------------------- the recorder is busy, the button */

static bool busy_from_2_to_5_minutes(uint64_t f)
{
    return f >= SEC(120) && f < SEC(300);
}

static void test_it_never_sleeps_while_the_recorder_is_busy_and_a_busy_recorder_wakes_it_at_once(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 600, -90, 0}};
    uint32_t sleeps_at_busy = 0;

    world_init(&w, s, 1);
    w.busy = busy_from_2_to_5_minutes;
    while (w.frame < SEC(120) && tick(&w)) {
    }
    TEST_ASSERT_TRUE(mf_ms_asleep(&w.ms));                            /* it was asleep when the recorder became busy */
    TEST_ASSERT_TRUE(tick(&w));
    TEST_ASSERT_EQUAL_INT(MF_MS_LISTEN, w.ms.state);                  /* ... and woke in the same pass */
    sleeps_at_busy = w.ms.stats.sleeps;
    while (w.frame < SEC(300) && tick(&w)) {
        TEST_ASSERT_EQUAL_INT(MF_MS_LISTEN, w.ms.state);
    }
    TEST_ASSERT_EQUAL_UINT32(sleeps_at_busy, w.ms.stats.sleeps);
    run_all(&w);
    TEST_ASSERT_GREATER_THAN_UINT32(sleeps_at_busy, w.ms.stats.sleeps);      /* free again: it sleeps again */
    world_free(&w);
}

static bool press_for_three_frames(uint64_t f)
{
    return f >= SEC(100) && f < SEC(100) + 3u;
}

static void test_a_press_while_asleep_wakes_it_and_a_tap_over_before_the_first_frame_is_not_lost(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 130, -90, 0}};
    int down_seen = 0;

    world_init(&w, s, 1);
    w.button = press_for_three_frames;
    while (w.frame < SEC(100) && tick(&w)) {
    }
    TEST_ASSERT_TRUE(mf_ms_asleep(&w.ms));
    TEST_ASSERT_TRUE(tick(&w));                                       /* the press is seen: the wake is this pass */
    TEST_ASSERT_EQUAL_INT(MF_MS_LISTEN, w.ms.state);
    TEST_ASSERT_EQUAL_UINT32(1, w.ms.stats.wakes_other);
    /* the first frame of the recorder comes two frames later, when the tap is over: the recorder still sees the press once */
    for (int i = 0; i < 6; i++) {
        bool down = mf_ms_button(&w.ms, false);

        down_seen += down ? 1 : 0;
    }
    TEST_ASSERT_EQUAL_INT(1, down_seen);
    TEST_ASSERT_FALSE(mf_ms_button(&w.ms, false));
    TEST_ASSERT_TRUE(mf_ms_button(&w.ms, true));                      /* a press now is a press */
    world_free(&w);
}

/* ---------------------------------------------------------------- fail safe */

static void test_a_wake_that_cannot_restart_the_microphone_ends_sleep_for_good_and_keeps_trying(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 400, -90, 0}};

    world_init(&w, s, 1);
    w.fail_wakes = 6;
    w.busy = busy_from_2_to_5_minutes;
    run_all(&w);
    TEST_ASSERT_EQUAL_INT(MF_MS_WHY_WAKE_FAILED, mf_ms_off_because(&w.ms));
    TEST_ASSERT_EQUAL_UINT32(6, w.ms.stats.wake_fail);
    TEST_ASSERT_EQUAL_INT(MF_MS_LISTEN, w.ms.state);                  /* the seventh try worked: it listens */
    TEST_ASSERT_EQUAL_UINT32(1, w.ms.stats.sleeps);                   /* and never slept again, in a quiet night */
    TEST_ASSERT_EQUAL_STRING("wake_failed", mf_ms_why_name(mf_ms_off_because(&w.ms)));
    world_free(&w);
}

static void test_a_microphone_that_never_restarts_is_asked_again_for_ever(void)
{
    mf_ms_t m;
    mf_ms_in_t in = {.busy = true};
    uint64_t t = 1000000;
    int asks = 0;

    mf_ms_init(&m, NULL, 0);
    m.state = MF_MS_ASLEEP;
    m.slept = true;
    m.asleep_since_ms = t - 5000;
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_WAKE, mf_ms_step(&m, &in, t));
    for (int i = 0; i < 100; i++) {
        mf_ms_woke(&m, false, t);
        t += 100;
        if (mf_ms_step(&m, &in, t) == MF_MS_ACT_WAKE) {
            asks++;
        }
        t += 3000;
        TEST_ASSERT_EQUAL_INT(MF_MS_ACT_WAKE, mf_ms_step(&m, &in, t));
    }
    TEST_ASSERT_EQUAL_INT(MF_MS_WAKING, m.state);                     /* still waking: it is not a state that gives up */
    TEST_ASSERT_EQUAL_INT(MF_MS_WHY_WAKE_FAILED, m.why);
    TEST_ASSERT_EQUAL_INT(0, asks);                                   /* inside the pause between two tries it does not ask */
}

static void test_a_failed_setup_goes_back_to_listening_for_good(void)
{
    static W w;
    ag_seg_t s[] = {{AG_QUIET, 3600, -90, 0}};

    world_init(&w, s, 1);
    w.fail_enter = true;
    run_all(&w);
    TEST_ASSERT_EQUAL_INT(MF_MS_WHY_SETUP_FAILED, mf_ms_off_because(&w.ms));
    TEST_ASSERT_EQUAL_INT(MF_MS_LISTEN, w.ms.state);
    TEST_ASSERT_EQUAL_INT(1, w.act_sleep);                            /* one try, and no more */
    TEST_ASSERT_EQUAL_UINT64(0, w.ms.stats.asleep_ms);
    world_free(&w);
}

/* The report that two CV1 pendants woke at once, every time: the WAKE line was high within 5 ms
 * of arming. Two ways the fake can do that: high as the hardware arms, and rising a few milliseconds later. Either way: three tries, then it listens
 * for good, keeps every frame but those of the tries, and counts the false wakes. */
static bool pin_always(uint64_t f)
{
    (void)f;
    return true;
}

static void expect_given_up_after_three_tries(const W *w, uint64_t total_frames)
{
    TEST_ASSERT_EQUAL_INT(MF_MS_WHY_WAKE_STUCK, mf_ms_off_because(&w->ms));
    TEST_ASSERT_EQUAL_STRING("wake_stuck", mf_ms_why_name(mf_ms_off_because(&w->ms)));
    TEST_ASSERT_EQUAL_UINT32(3, w->ms.stats.sleeps);                  /* three tries, and no loop */
    TEST_ASSERT_EQUAL_UINT32(3, w->ms.stats.immediate);               /* each one counted as a false wake */
    TEST_ASSERT_EQUAL_UINT32(1, w->ms.stats.stuck);
    TEST_ASSERT_EQUAL_UINT32(0, w->ms.stats.wakes_speech);
    TEST_ASSERT_EQUAL_INT(MF_MS_LISTEN, w->ms.state);                 /* and the microphone runs */
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(3u * 2u, total_frames - w->delivered);       /* the audio lost: at most two frames a try, 120 ms in all */
}

static void test_a_microphone_that_wakes_at_once_every_time_is_given_up_after_three_tries_and_loses_nothing_more(void)
{
    static W armed_high, rises_later;
    ag_seg_t s[] = {{AG_QUIET, 1200, -90, 0}};

    world_init(&armed_high, s, 1);
    armed_high.pin_stuck = true;                                      /* high as the hardware arms */
    run_all(&armed_high);
    expect_given_up_after_three_tries(&armed_high, armed_high.frame);
    world_init(&rises_later, s, 1);
    rises_later.pin = pin_always;                                     /* rises one frame (20 ms) after arming */
    run_all(&rises_later);
    expect_given_up_after_three_tries(&rises_later, rises_later.frame);
    world_free(&armed_high);
    world_free(&rises_later);
}

static void test_sound_during_the_entry_is_a_wake_at_once_and_is_not_time_asleep(void)
{
    mf_ms_t m;
    mf_ms_in_t in = {0};
    uint64_t t = 60000;

    mf_ms_init(&m, NULL, 0);
    m.floor_ok = true;
    m.floor_db = -90.0f;
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_SLEEP, mf_ms_step(&m, &in, t));
    mf_ms_entered(&m, true, true, t + 15);                            /* the pin was high as the hardware armed */
    TEST_ASSERT_EQUAL_INT(MF_MS_WAKING, m.state);
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_WAKE, mf_ms_step(&m, &in, t + 15));
    mf_ms_woke(&m, true, t + 20);
    TEST_ASSERT_EQUAL_UINT32(1, m.stats.immediate);
    TEST_ASSERT_EQUAL_UINT32(30000, m.hold_ms);
    TEST_ASSERT_EQUAL_UINT64(5, m.stats.asleep_ms);
    /* a sound a short while after it armed is the same */
    m.last_sound_ms = 0;
    in.busy = false;
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_SLEEP, mf_ms_step(&m, &in, t + 100000));
    mf_ms_entered(&m, true, false, t + 100001);
    in.wake_pin = true;
    TEST_ASSERT_EQUAL_INT(MF_MS_ACT_WAKE, mf_ms_step(&m, &in, t + 100300));
    TEST_ASSERT_EQUAL_INT(MF_MS_WAKE_IMMEDIATE, m.wake_kind);
    TEST_ASSERT_EQUAL_UINT32(2, m.stats.immediate);
}

/* ---------------------------------------------------------------- the recorder's side */

static int enc80(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap)
{
    (void)ctx;
    (void)pcm;
    (void)cap;
    memset(out, 0, 80);
    return 80;
}

static void test_the_recorder_says_when_it_is_busy_and_forgets_the_pre_roll_but_not_the_background_at_a_sleep(void)
{
    static simcard_t card;
    static mf_store_t st;
    static mf_dev_t dev;
    static mf_rec_t rec;
    static uint8_t pre[64 * 1024];
    mf_store_cfg_t cfg = {.memo_bytes = 2 * 1024 * 1024, .slot_bytes = 64 * 1024};
    mf_capability_t cap = mf_cap_dk2;
    mf_rec_cfg_t rc = {.dev = &dev, .encode = enc80, .preroll_buf = pre, .preroll_cap = sizeof(pre)};
    int16_t quiet[MF_FRAME_SAMPLES] = {0};
    float floor_before;

    sim_init(&card, 40000);
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    mf_store_mount(&st);
    mf_store_format(&st);
    strcpy(cap.device_id, "dk2-0001");
    mf_dev_init(&dev, &st, &cap, 0);
    mf_rec_init(&rec, &rc);
    TEST_ASSERT_FALSE(mf_rec_busy(&rec));
    for (uint32_t f = 0; f < 400; f++) {
        for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
            quiet[i] = (int16_t)((i * 7u + f) % 21u) - 10;
        }
        (void)mf_rec_frame(&rec, quiet, false, (uint64_t)f * FRAME_MS);
    }
    TEST_ASSERT_GREATER_THAN_UINT32(0, mf_preroll_count(&rec.pre));
    floor_before = rec.vad.floor_db;
    mf_rec_mic_slept(&rec);
    TEST_ASSERT_EQUAL_UINT32(0, mf_preroll_count(&rec.pre));
    TEST_ASSERT_EQUAL_FLOAT(floor_before, rec.vad.floor_db);
    TEST_ASSERT_EQUAL_UINT32(400, rec.vad.frames);
    dev.policy.detector.mode = MF_DETECT_ALWAYS_RECORD;
    TEST_ASSERT_TRUE(mf_rec_busy(&rec));
    dev.policy.detector.mode = MF_DETECT_PUSH_TO_TALK;
    TEST_ASSERT_TRUE(mf_rec_busy(&rec));
    dev.policy.detector.mode = MF_DETECT_ALWAYS_ON;
    TEST_ASSERT_FALSE(mf_rec_busy(&rec));
    sim_free(&card);
}

void setUp(void) {}
void tearDown(void) {}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_threshold_follows_the_learned_background_and_a_loud_place_does_not_sleep);
    RUN_TEST(test_a_quiet_night_sleeps_nearly_all_of_the_time);
    RUN_TEST(test_speech_after_a_sleep_wakes_the_microphone_and_the_detector_still_knows_the_room);
    RUN_TEST(test_a_wake_is_not_speech_by_itself);
    RUN_TEST(test_a_loud_street_and_a_car_never_sleep_and_a_soft_street_sleeps_without_flapping);
    RUN_TEST(test_a_rumble_that_only_the_hardware_hears_backs_the_hold_off_instead_of_flapping);
    RUN_TEST(test_short_bangs_wake_it_but_never_start_a_recording_and_the_threshold_rises);
    RUN_TEST(test_it_never_sleeps_while_the_recorder_is_busy_and_a_busy_recorder_wakes_it_at_once);
    RUN_TEST(test_a_press_while_asleep_wakes_it_and_a_tap_over_before_the_first_frame_is_not_lost);
    RUN_TEST(test_a_wake_that_cannot_restart_the_microphone_ends_sleep_for_good_and_keeps_trying);
    RUN_TEST(test_a_microphone_that_never_restarts_is_asked_again_for_ever);
    RUN_TEST(test_a_failed_setup_goes_back_to_listening_for_good);
    RUN_TEST(test_a_microphone_that_wakes_at_once_every_time_is_given_up_after_three_tries_and_loses_nothing_more);
    RUN_TEST(test_sound_during_the_entry_is_a_wake_at_once_and_is_not_time_asleep);
    RUN_TEST(test_the_recorder_says_when_it_is_busy_and_forgets_the_pre_roll_but_not_the_background_at_a_sleep);
    return UNITY_END();
}
