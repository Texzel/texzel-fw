/* pairing by physical presence (core/mf_pair.h). Two layers. First the state machine alone, driven by a fake clock of 20 ms frames:
 * the 5 s hold, the 60 s window, the owner's one press, the 10 s unpair, and what the recorder is shown of the button. Then the same machine in
 * front of the recorder (core/mf_rec.c), played as the application loop plays it, to hold the gestures apart: a 5 s hold leaves no memo, the 3 s hold
 * that stops a meeting never opens the window, a press that ends a memo never counts, and a button held from the start never counts.
 * Nothing here proves the feel of the button or the radio. */
#include <stdio.h>
#include <string.h>

#include "audiogen.h"
#include "fixture.h"
#include "mf_adv.h"
#include "mf_pair.h"
#include "mf_rec.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

void setUp(void) {}
static bool rig;
static void down_loop(void);
void tearDown(void)
{
    down_loop();
}

#define STEP_MS 20u

/* ---------------------------------------------------------------- the state machine alone */

static mf_pair_t P;
static uint64_t T;                                  /* ms */
static uint32_t SEEN;                               /* every event bit since the last clear */
static int count_open, count_unpair, count_accept, count_reject, count_remind, count_timeout;

static void clear_seen(void)
{
    SEEN = 0;
    count_open = count_unpair = count_accept = count_reject = count_remind = count_timeout = 0;
}

static void begin(void)
{
    mf_pair_init(&P, false);
    T = 1000;
    clear_seen();
}

static void count(uint32_t ev)
{
    SEEN |= ev;
    count_open += (ev & MF_PAIR_EV_OPENED) != 0;
    count_unpair += (ev & MF_PAIR_EV_UNPAIR) != 0;
    count_accept += (ev & MF_PAIR_EV_ACCEPT) != 0;
    count_reject += (ev & MF_PAIR_EV_REJECT) != 0;
    count_remind += (ev & MF_PAIR_EV_REMIND) != 0;
    count_timeout += (ev & MF_PAIR_EV_TIMEOUT) != 0;
}

/* `ms` of time with the button as given, idle (nothing recording) unless said. */
static void run(uint32_t ms, bool down, bool recording, bool meeting)
{
    for (uint32_t t = 0; t < ms; t += STEP_MS) {
        count(mf_pair_frame(&P, down, recording, meeting, T));
        T += STEP_MS;
    }
}

static void hold_idle(uint32_t ms)
{
    run(ms, true, false, false);
}

static void release(uint32_t ms)
{
    run(ms, false, false, false);
}

static void test_a_hold_of_5_seconds_while_idle_opens_the_window_once(void)
{
    begin();
    hold_idle(4900);
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_INT(0, count_open);
    hold_idle(200);
    TEST_ASSERT_TRUE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_INT(1, count_open);
    TEST_ASSERT_TRUE(SEEN & MF_PAIR_EV_DROP_CAPTURE);
    hold_idle(3000);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, count_open, "one hold opens the window once");
    TEST_ASSERT_EQUAL_INT(0, count_unpair);
}

static void test_a_shorter_hold_does_nothing(void)
{
    begin();
    hold_idle(4800);
    release(100);
    hold_idle(4800);
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_UINT32(0, SEEN);
}

static void test_a_hold_that_began_while_recording_never_counts(void)
{
    begin();
    run(20000, true, true, false);                  /* the press that ends a memo, held for 20 s */
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_UINT32(0, SEEN);
    release(100);
    TEST_ASSERT_EQUAL_UINT32(0, SEEN);
}

static void test_a_commanded_capture_that_starts_under_the_hold_cancels_it(void)
{
    begin();
    hold_idle(3000);
    run(10000, true, true, true);                   /* a meeting began at 3 s: the 3 s hold of the recorder is its own */
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_INT(0, count_open);
    TEST_ASSERT_EQUAL_INT(0, count_unpair);
}

static void test_a_button_down_at_the_start_has_no_edge_and_never_counts(void)
{
    mf_pair_init(&P, true);                         /* held through the boot, as boot_gesture waits for */
    T = 0;
    clear_seen();
    hold_idle(30000);
    TEST_ASSERT_EQUAL_UINT32(0, SEEN);
    release(100);
    hold_idle(5200);                                /* a real new press does count */
    TEST_ASSERT_EQUAL_INT(1, count_open);
}

static void test_the_window_closes_after_60_seconds_with_a_long_pulse(void)
{
    begin();
    hold_idle(5200);
    release(100);
    clear_seen();
    release(59000);
    TEST_ASSERT_TRUE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_INT(0, count_timeout);
    release(1500);
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_INT(1, count_timeout);
    TEST_ASSERT_TRUE(SEEN & MF_PAIR_EV_CLOSED);
    TEST_ASSERT_FALSE_MESSAGE(SEEN & MF_PAIR_EV_REJECT, "no pairing waited, so nothing to cancel");
}

static void test_a_request_outside_the_window_is_refused(void)
{
    begin();
    TEST_ASSERT_FALSE(mf_pair_request(&P, T));
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
}

static void test_one_press_accepts_the_code_and_the_press_is_not_a_memo(void)
{
    begin();
    hold_idle(5200);
    release(100);
    TEST_ASSERT_TRUE(mf_pair_request(&P, T));
    clear_seen();
    release(3100);                                  /* waiting: a short pulse every 1.5 s */
    TEST_ASSERT_GREATER_OR_EQUAL_INT(2, count_remind);
    TEST_ASSERT_LESS_OR_EQUAL_INT(3, count_remind);
    TEST_ASSERT_EQUAL_INT(0, count_accept);
    count(mf_pair_frame(&P, true, false, false, T));        /* the press */
    T += STEP_MS;
    TEST_ASSERT_EQUAL_INT(1, count_accept);
    TEST_ASSERT_FALSE_MESSAGE(mf_pair_button(&P, true), "the recorder must not see the accepting press");
    int reminds = count_remind;
    hold_idle(3000);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, count_accept, "one press, one answer");
    TEST_ASSERT_EQUAL_INT_MESSAGE(reminds, count_remind, "no reminder after the press");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, count_open, "the accepting press is not a pairing hold, whatever its length");
    TEST_ASSERT_EQUAL_UINT32(MF_PAIR_EV_CLOSED, mf_pair_done(&P));
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    release(100);
    TEST_ASSERT_TRUE_MESSAGE(mf_pair_button(&P, true), "the next press is the recorder's again");
}

static void test_nobody_pressing_cancels_the_pairing_after_30_seconds(void)
{
    begin();
    hold_idle(5200);
    release(100);
    TEST_ASSERT_TRUE(mf_pair_request(&P, T));
    clear_seen();
    release(29000);
    TEST_ASSERT_TRUE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_INT(0, count_reject);
    release(1500);
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    TEST_ASSERT_EQUAL_INT(1, count_reject);
    TEST_ASSERT_EQUAL_INT(1, count_timeout);
}

static void test_a_press_in_the_open_window_with_no_request_is_the_recorder_s(void)
{
    begin();
    hold_idle(5200);
    release(100);
    clear_seen();
    hold_idle(300);                                 /* a tap for a memo */
    TEST_ASSERT_TRUE(mf_pair_button(&P, true));
    TEST_ASSERT_EQUAL_UINT32(0, SEEN);
}

static void test_holding_on_to_10_seconds_forgets_every_bond_once(void)
{
    begin();
    hold_idle(9800);
    TEST_ASSERT_EQUAL_INT(0, count_unpair);
    hold_idle(400);
    TEST_ASSERT_EQUAL_INT(1, count_unpair);
    TEST_ASSERT_EQUAL_INT(1, count_open);
    TEST_ASSERT_FALSE_MESSAGE(mf_pair_window_open(&P), "the window closes with the bonds");
    hold_idle(10000);
    TEST_ASSERT_EQUAL_INT(1, count_unpair);
    TEST_ASSERT_FALSE(mf_pair_button(&P, true));
    release(100);
    TEST_ASSERT_TRUE(mf_pair_button(&P, true));
}

static void test_a_new_hold_in_an_open_window_counts_from_its_own_press(void)
{
    begin();
    hold_idle(5200);
    release(30000);
    TEST_ASSERT_TRUE(mf_pair_window_open(&P));
    clear_seen();
    hold_idle(5200);                                /* the window opens again and runs 60 s from here */
    TEST_ASSERT_EQUAL_INT(1, count_open);
    release(55000);
    TEST_ASSERT_TRUE(mf_pair_window_open(&P));
    hold_idle(10100);                               /* 10 s from this press forgets the bonds */
    TEST_ASSERT_EQUAL_INT(1, count_unpair);
}

static void test_the_loop_is_told_when_to_look_next(void)
{
    begin();
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, mf_pair_next_ms(&P, T));
    count(mf_pair_frame(&P, true, false, false, T));
    TEST_ASSERT_EQUAL_UINT32(5000, mf_pair_next_ms(&P, T));
    T += 2000;
    count(mf_pair_frame(&P, true, false, false, T));
    TEST_ASSERT_EQUAL_UINT32(3000, mf_pair_next_ms(&P, T));
    T += 3000;
    count(mf_pair_frame(&P, true, false, false, T));
    TEST_ASSERT_EQUAL_INT(1, count_open);
    TEST_ASSERT_EQUAL_UINT32(5000, mf_pair_next_ms(&P, T));       /* the 10 s mark, 5 s on; the window's end is 60 s away */
    count(mf_pair_frame(&P, false, false, false, T + 100));
    TEST_ASSERT_EQUAL_UINT32(59900, mf_pair_next_ms(&P, T + 100));
}

/* ---------------------------------------------------------------- the gestures in front of the recorder */

#define PKT 80u

static simcard_t card;
static mf_store_t st;
static mf_dev_t dev;
static mf_rec_t rec;
static ag_t ag;
static uint8_t pre_buf[64 * 1024];
static uint32_t enc_n;
static uint64_t F;
static uint32_t REC_EV;
static mf_store_cfg_t cfg = {.memo_bytes = 2 * 1024 * 1024, .slot_bytes = 64 * 1024};
static char ANS[1024];
static mf_cmd_t C;

static int enc(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap)
{
    (void)ctx;
    (void)pcm;
    (void)cap;
    memset(out, 0, PKT);
    memcpy(out, &enc_n, sizeof(enc_n));
    enc_n++;
    return (int)PKT;
}

static void ignore_pulse(void *ctx, mf_pulse_t k)
{
    (void)ctx;
    (void)k;
}

static const mf_indicators_t ind = {.pulse = ignore_pulse};

/* A recorder on its default rules with the clock corrected. `speech` plays the recorded voice all the time; otherwise the room is quiet. */
static void up_scene(const ag_seg_t *scene, int n, bool button_down_at_start)
{
    static const char set_time[] = "{\"cmd\":\"set_time\",\"wall_ms\":1700000000000}";
    mf_capability_t cap = mf_cap_dk2;
    mf_rec_cfg_t rc = {.dev = &dev, .ind = &ind, .encode = enc, .preroll_buf = pre_buf, .preroll_cap = sizeof(pre_buf), .segment_s = 30};

    enc_n = 0;
    F = 0;
    REC_EV = 0;
    sim_init(&card, 40000);
    rig = true;
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    mf_store_mount(&st);
    mf_store_format(&st);
    strcpy(cap.device_id, "dk2-0001");
    mf_dev_init(&dev, &st, &cap, 0);
    mf_rec_init(&rec, &rc);
    TEST_ASSERT_TRUE(ag_init(&ag, scene, n, 777));
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(set_time, (int)strlen(set_time), &C));
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &C, 0));
    mf_pair_init(&P, button_down_at_start);
    clear_seen();
}

/* `speech` plays the recorded voice all the time; otherwise the room is quiet. */
static void up(bool speech, bool button_down_at_start)
{
    ag_seg_t talk[] = {{AG_QUIET, 1000, -62, -28}};
    ag_seg_t hush[] = {{AG_QUIET, 1000, -62, 0}};

    up_scene(speech ? talk : hush, 1, button_down_at_start);
}

static void down_loop(void)
{
    if (rig) {
        ag_free(&ag);
        sim_free(&card);
        rig = false;
    }
}

/* One 20 ms frame as the application loop plays it (app/src/mf_app.c: pair_step, then the recorder with the masked button). */
static void frame(bool raw_down)
{
    int16_t pcm[MF_FRAME_SAMPLES];
    uint64_t now = F * MF_VAD_FRAME_MS;
    bool recording = rec.cap_active || rec.meet_active || rec.amb_open;
    uint32_t ev = mf_pair_frame(&P, raw_down, recording, rec.meet_active, now);

    count(ev);
    if (ev & MF_PAIR_EV_DROP_CAPTURE) {
        REC_EV |= mf_rec_drop_capture(&rec, now);
    }
    TEST_ASSERT_TRUE(ag_next(&ag, pcm));
    REC_EV |= mf_rec_frame(&rec, pcm, mf_pair_button(&P, raw_down), now);
    F++;
}

static void play(uint32_t ms, bool down)
{
    for (uint32_t t = 0; t < ms; t += STEP_MS) {
        frame(down);
    }
}

static int memos_in_store(void)
{
    mf_seg_t segs[64];
    int n = mf_store_list(&st, segs, 64), memos = 0;

    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, n);
    for (int i = 0; i < n; i++) {
        memos += segs[i].klass == MF_CLASS_INSTRUCTION && !(segs[i].flags & MF_SEGF_DROPPED);
    }
    return memos;
}

static void send(const char *json)
{
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(json, (int)strlen(json), &C));
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &C, F * MF_VAD_FRAME_MS));
    TEST_ASSERT_GREATER_THAN_INT(0, mf_rec_capture(&rec, &C, F * MF_VAD_FRAME_MS, ANS, sizeof(ANS)));
}

static void test_a_5_second_hold_in_a_quiet_room_opens_the_window_and_leaves_no_memo(void)
{
    up(false, false);
    play(2000, false);
    play(5400, true);
    TEST_ASSERT_EQUAL_INT(1, count_open);
    TEST_ASSERT_TRUE(mf_pair_window_open(&P));
    TEST_ASSERT_FALSE_MESSAGE(rec.cap_active, "the memo the first press began is dropped at 5 s");
    play(500, false);
    play(2000, false);
    TEST_ASSERT_EQUAL_INT(0, memos_in_store());
    TEST_ASSERT_EQUAL_INT(0, REC_EV & MF_EV_MEMO_KEPT);
    down_loop();
}

static void test_pairing_waits_for_a_quiet_moment_while_the_ambient_recorder_runs(void)
{
    up(true, false);
    play(6000, false);                              /* the voice is on all the time: the ambient recorder runs, so this press is not idle */
    TEST_ASSERT_TRUE(rec.amb_open);
    play(7000, true);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, count_open, "ambient recording counts as recording: pairing waits for a quiet moment");
    down_loop();
}

/* A quiet room for 3 s, then the voice: the press at 2.8 s finds the recorder idle and the speech starts under the hold. */
static void speech_under_the_hold(bool ptt)
{
    ag_seg_t scene[] = {{AG_QUIET, 3.0, -62, 0}, {AG_QUIET, 1000, -62, -28}};

    up_scene(scene, 2, false);
    if (ptt) {
        dev.policy.ptt.gesture = MF_MEMO_GESTURE_PTT;
    }
    play(2800, false);
}

static void test_a_short_hold_over_speech_makes_a_memo_as_it_always_did(void)
{
    speech_under_the_hold(true);
    play(3000, true);
    play(500, false);
    TEST_ASSERT_EQUAL_INT(0, count_open);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, memos_in_store(), "the control: a 3 s hold with speech is a memo");
    TEST_ASSERT_TRUE(REC_EV & MF_EV_MEMO_KEPT);
}

static void test_the_5_second_hold_drops_the_memo_the_first_press_began(void)
{
    speech_under_the_hold(true);
    play(5400, true);
    play(500, false);
    play(2000, false);
    TEST_ASSERT_EQUAL_INT(1, count_open);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, memos_in_store(), "the pairing hold leaves no memo, though there was speech under it");
    TEST_ASSERT_FALSE(REC_EV & MF_EV_MEMO_KEPT);
    TEST_ASSERT_TRUE(REC_EV & MF_EV_MEMO_DISCARDED);
}

static void test_the_5_second_hold_drops_the_memo_in_tap_mode_too(void)
{
    speech_under_the_hold(false);
    play(5400, true);
    play(500, false);
    TEST_ASSERT_EQUAL_INT(1, count_open);
    TEST_ASSERT_FALSE(rec.cap_active);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, memos_in_store(), "no memo is left open for a later tap to end");
}

static void test_the_hold_in_ptt_mode_opens_the_window_and_keeps_no_memo(void)
{
    up(false, false);
    dev.policy.ptt.gesture = MF_MEMO_GESTURE_PTT;
    play(2000, false);
    play(5400, true);
    TEST_ASSERT_EQUAL_INT(1, count_open);
    play(300, false);
    play(2000, false);
    TEST_ASSERT_EQUAL_INT(0, memos_in_store());
    TEST_ASSERT_FALSE(rec.cap_active);
    down_loop();
}

static void test_the_3_second_hold_that_stops_a_meeting_never_opens_the_window(void)
{
    up(true, false);
    play(2000, false);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    TEST_ASSERT_TRUE(rec.meet_active);
    play(1000, false);
    play(12000, true);                              /* held for 12 s: past 3 s, 5 s and 10 s */
    TEST_ASSERT_FALSE_MESSAGE(rec.meet_active, "the 3 s hold still stops the meeting");
    TEST_ASSERT_EQUAL_INT(0, count_open);
    TEST_ASSERT_EQUAL_INT(0, count_unpair);
    TEST_ASSERT_FALSE(mf_pair_window_open(&P));
    play(2000, false);
    down_loop();
}

static void test_a_press_that_ends_a_memo_never_opens_the_window(void)
{
    up(false, false);                                /* a quiet room: no ambient recording, so only the memo counts as recording */
    play(2000, false);
    play(200, true);                                 /* first tap: the memo starts */
    play(1000, false);
    TEST_ASSERT_TRUE(rec.cap_active);
    play(12000, true);                               /* the second press ends it, and is held for 12 s */
    TEST_ASSERT_EQUAL_INT(0, count_open);
    TEST_ASSERT_EQUAL_INT(0, count_unpair);
    down_loop();
}

static void test_the_boot_hold_is_not_a_pairing_hold(void)
{
    up(false, true);                                 /* the button was down when the loop started: boot_gesture waited for it */
    play(20000, true);
    TEST_ASSERT_EQUAL_INT(0, count_open);
    TEST_ASSERT_EQUAL_INT(0, count_unpair);
    down_loop();
}

static void test_a_plain_memo_tap_is_still_a_memo_while_the_window_is_open(void)
{
    up(false, false);
    play(2000, false);
    play(5400, true);
    play(500, false);
    TEST_ASSERT_TRUE(mf_pair_window_open(&P));
    play(200, true);                                 /* a tap in the window, no phone has asked */
    TEST_ASSERT_TRUE_MESSAGE(rec.cap_active, "the window does not take the memo gesture");
    TEST_ASSERT_EQUAL_INT(0, count_accept);
    down_loop();
}

/* ---------------------------------------------------------------- the advertisement of a recorder with no bond */

static void test_an_unbonded_advertisement_says_nothing_about_a_memo_or_a_holder(void)
{
    uint8_t real[MF_ADV_MFG_LEN], hidden[MF_ADV_MFG_LEN];

    TEST_ASSERT_EQUAL_INT(MF_ADV_MFG_LEN, mf_adv_mfg(2, 1, 0, 0, false, real));
    memcpy(hidden, real, sizeof(hidden));
    mf_adv_mfg_hide(hidden);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_RANK_MEMO, real[6]);
    TEST_ASSERT_EQUAL_UINT8(2, real[5]);
    TEST_ASSERT_EQUAL_UINT8(0xFF, hidden[5]);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_RANK_NOTHING, hidden[6]);
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(real[i], hidden[i], "the layout, the company id and the version stay");
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_hold_of_5_seconds_while_idle_opens_the_window_once);
    RUN_TEST(test_a_shorter_hold_does_nothing);
    RUN_TEST(test_a_hold_that_began_while_recording_never_counts);
    RUN_TEST(test_a_commanded_capture_that_starts_under_the_hold_cancels_it);
    RUN_TEST(test_a_button_down_at_the_start_has_no_edge_and_never_counts);
    RUN_TEST(test_the_window_closes_after_60_seconds_with_a_long_pulse);
    RUN_TEST(test_a_request_outside_the_window_is_refused);
    RUN_TEST(test_one_press_accepts_the_code_and_the_press_is_not_a_memo);
    RUN_TEST(test_nobody_pressing_cancels_the_pairing_after_30_seconds);
    RUN_TEST(test_a_press_in_the_open_window_with_no_request_is_the_recorder_s);
    RUN_TEST(test_holding_on_to_10_seconds_forgets_every_bond_once);
    RUN_TEST(test_a_new_hold_in_an_open_window_counts_from_its_own_press);
    RUN_TEST(test_the_loop_is_told_when_to_look_next);
    RUN_TEST(test_a_5_second_hold_in_a_quiet_room_opens_the_window_and_leaves_no_memo);
    RUN_TEST(test_pairing_waits_for_a_quiet_moment_while_the_ambient_recorder_runs);
    RUN_TEST(test_a_short_hold_over_speech_makes_a_memo_as_it_always_did);
    RUN_TEST(test_the_5_second_hold_drops_the_memo_the_first_press_began);
    RUN_TEST(test_the_5_second_hold_drops_the_memo_in_tap_mode_too);
    RUN_TEST(test_the_hold_in_ptt_mode_opens_the_window_and_keeps_no_memo);
    RUN_TEST(test_the_3_second_hold_that_stops_a_meeting_never_opens_the_window);
    RUN_TEST(test_a_press_that_ends_a_memo_never_opens_the_window);
    RUN_TEST(test_the_boot_hold_is_not_a_pairing_hold);
    RUN_TEST(test_a_plain_memo_tap_is_still_a_memo_while_the_window_is_open);
    RUN_TEST(test_an_unbonded_advertisement_says_nothing_about_a_memo_or_a_holder);
    return UNITY_END();
}
