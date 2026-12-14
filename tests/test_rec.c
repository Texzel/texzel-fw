/* the speech detector, the pre-roll and the memo gesture, on recorded speech over generated background and a fake clock.
 * Nothing here proves the numbers on a real microphone:
 * that is a check on a board. */
#include <stdio.h>
#include <string.h>

#include "audiogen.h"
#include "fixture.h"
#include "mf_rec.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

#define PKT 80u

static simcard_t card;
static mf_store_t st;
static mf_dev_t dev;
static mf_rec_t rec;
static ag_t ag;
static uint8_t pre_buf[64 * 1024];
static uint32_t enc_n;
static int pulses[3];
static mf_store_cfg_t cfg = {.memo_bytes = 2 * 1024 * 1024, .slot_bytes = 64 * 1024};

static int enc(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap)
{
    (void)ctx;
    (void)pcm;
    (void)cap;
    memset(out, 0, PKT);
    memcpy(out, &enc_n, sizeof(enc_n));              /* the packet says which frame it is */
    enc_n++;
    return (int)PKT;
}

static void pulse(void *ctx, mf_pulse_t k)
{
    (void)ctx;
    pulses[k]++;
}

static const mf_indicators_t ind = {.pulse = pulse};

/* a board with the cue hook, which counts each cue and the frame of the first one */
static int cues[MF_CUE_COUNT];
static uint64_t cue_at[MF_CUE_COUNT];
static uint64_t cur_frame;

static void cue_fn(void *ctx, uint8_t kind)
{
    (void)ctx;
    if (!cues[kind]++) {
        cue_at[kind] = cur_frame;
    }
}

static const mf_indicators_t ind_cue = {.pulse = pulse, .cue = cue_fn};
static const mf_indicators_t *use_ind = &ind;

static void up(void)
{
    mf_capability_t cap = mf_cap_dk2;
    mf_rec_cfg_t rc = {.dev = &dev, .ind = use_ind, .encode = enc, .preroll_buf = pre_buf, .preroll_cap = sizeof(pre_buf)};

    memset(pulses, 0, sizeof(pulses));
    memset(cues, 0, sizeof(cues));
    memset(cue_at, 0, sizeof(cue_at));
    enc_n = 0;
    sim_init(&card, 40000);
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    mf_store_mount(&st);
    mf_store_format(&st);
    strcpy(cap.device_id, "dk2-0001");
    mf_dev_init(&dev, &st, &cap, 0);
    mf_rec_init(&rec, &rc);
}

void setUp(void) {}
void tearDown(void)
{
    use_ind = &ind;
    ag_free(&ag);
    sim_free(&card);
}

/* Run the scene; `btn` says if the button is down at a given frame (may be NULL). Returns the event bits seen, OR-ed. */
typedef bool (*btn_fn)(uint64_t frame);
static uint64_t first_ev[8];                       /* first frame of: ambient started, stopped, memo started, kept, discarded, double tap */
static int ev_count[8];

static void run(const ag_seg_t *segs, int n, btn_fn btn, uint64_t frames_limit)
{
    int16_t pcm[MF_FRAME_SAMPLES];
    uint64_t f = 0;

    memset(first_ev, 0xff, sizeof(first_ev));
    memset(ev_count, 0, sizeof(ev_count));
    TEST_ASSERT_TRUE(ag_init(&ag, segs, n, 12345));
    while (ag_next(&ag, pcm) && (!frames_limit || f < frames_limit)) {
        cur_frame = f;
        uint32_t ev = mf_rec_frame(&rec, pcm, btn ? btn(f) : false, f * MF_VAD_FRAME_MS);

        for (int b = 0; b < 6; b++) {
            if (ev & (1u << b)) {
                if (!ev_count[b]) {
                    first_ev[b] = f;
                }
                ev_count[b]++;
            }
        }
        f++;
    }
}

#define EV_AMB_START 0
#define EV_AMB_STOP 1
#define EV_MEMO_START 2
#define EV_MEMO_KEPT 3
#define EV_MEMO_DISC 4
#define EV_DOUBLE 5

/* ---------------------------------------------------------------- the detector */

static void test_speech_in_a_quiet_room_starts_a_recording_within_a_second_of_the_first_word(void)
{
    ag_seg_t s[] = {{AG_QUIET, 20, -62, 0}, {AG_QUIET, 20, -62, -26}};

    up();
    run(s, 2, NULL, 0);
    uint64_t onset = ag_onset_frame(&ag, 1);

    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_AMB_START] ? 0 : 1);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64_MESSAGE(1000, first_ev[EV_AMB_START], "must not start in the silence");
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(onset, first_ev[EV_AMB_START]);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64_MESSAGE(onset + 50, first_ev[EV_AMB_START], "within a second of the first word");
}

static void test_a_quiet_room_alone_never_triggers(void)
{
    ag_seg_t s[] = {{AG_QUIET, 120, -60, 0}};

    up();
    run(s, 1, NULL, 0);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_AMB_START]);
}

static void test_steady_traffic_and_a_car_do_not_hold_the_detector_open(void)
{
    ag_seg_t s[] = {{AG_STREET, 120, -38, 0}, {AG_CAR, 120, -30, 0}};

    up();
    run(s, 2, NULL, 0);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_AMB_START]);
}

static void test_speech_still_stands_out_over_traffic_and_in_a_car(void)
{
    ag_seg_t street[] = {{AG_STREET, 30, -40, 0}, {AG_STREET, 30, -40, -22}};
    ag_seg_t car[] = {{AG_CAR, 30, -34, 0}, {AG_CAR, 30, -34, -20}};

    up();
    run(street, 2, NULL, 0);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, ev_count[EV_AMB_START] > 0, "street");
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(ag_onset_frame(&ag, 1) + 75, first_ev[EV_AMB_START]);
    ag_free(&ag);
    sim_free(&card);
    up();
    run(car, 2, NULL, 0);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, ev_count[EV_AMB_START] > 0, "car");
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(ag_onset_frame(&ag, 1) + 75, first_ev[EV_AMB_START]);
}

static void test_walking_from_a_quiet_room_into_a_street_triggers_briefly_then_settles(void)
{
    ag_seg_t s[] = {{AG_QUIET, 20, -62, 0}, {AG_STREET, 90, -38, 0}};

    up();
    run(s, 2, NULL, 0);
    /* an accepted cost: a loud step is voiced for a moment. It must not still be recording a minute later. */
    if (ev_count[EV_AMB_START]) {
        TEST_ASSERT_GREATER_THAN_INT(0, ev_count[EV_AMB_STOP]);
    }
    TEST_ASSERT_FALSE(rec.amb_open);
}

static void test_recording_stops_after_the_hangover_and_a_pause_inside_it_does_not_split(void)
{
    ag_seg_t s[] = {{AG_QUIET, 10, -62, 0}, {AG_QUIET, 13, -62, -26}, {AG_QUIET, 40, -62, 0}};

    up();
    run(s, 3, NULL, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_AMB_START]);                            /* one segment: no split by the pauses */
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_AMB_STOP]);
    uint64_t speech_end = (uint64_t)(10 + 11) * 50;                              /* the clip is 11 s of the 13 s stretch */
    uint64_t gap = first_ev[EV_AMB_STOP] - speech_end;

    TEST_ASSERT_GREATER_OR_EQUAL_UINT64_MESSAGE(8 * 50, gap, "stays on for the hangover (10 s by default)");
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(14 * 50, gap);
}

static void test_the_pre_roll_keeps_the_first_words(void)
{
    ag_seg_t s[] = {{AG_QUIET, 10, -62, 0}, {AG_QUIET, 14, -62, -26}};
    mf_seg_t segs[8];
    uint8_t b[PKT];
    uint32_t first_frame;

    up();
    run(s, 2, NULL, 0);
    mf_rec_stop(&rec, 24 * 1000);
    int n = mf_store_list(&st, segs, 8);

    TEST_ASSERT_GREATER_THAN_INT(0, n);
    mf_seg_t g = segs[0];

    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, g.rec, g.seq));
    TEST_ASSERT_EQUAL_INT((int)PKT, mf_store_read(&st, g.rec, g.seq, 4, b, PKT));
    memcpy(&first_frame, b, 4);
    uint64_t onset = ag_onset_frame(&ag, 1);

    TEST_ASSERT_LESS_THAN_UINT64_MESSAGE(onset, first_frame, "the segment begins before the first word");
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(onset - 150, first_frame);               /* 3 s of pre-roll */
    TEST_ASSERT_GREATER_THAN_UINT64(0, first_frame);
}

static void test_the_pre_roll_can_be_one_to_five_seconds(void)
{
    mf_preroll_t p;
    uint8_t buf[4096], pk[10] = {0}, out[10];
    uint32_t fr;
    uint16_t len;

    mf_preroll_init(&p, buf, sizeof(buf));
    mf_preroll_set_seconds(&p, 1);
    for (uint32_t i = 0; i < 500; i++) {
        mf_preroll_push(&p, i, pk, 10);
    }
    TEST_ASSERT_EQUAL_UINT32(50, mf_preroll_count(&p));
    mf_preroll_set_seconds(&p, 9);
    for (uint32_t i = 500; i < 800; i++) {
        mf_preroll_push(&p, i, pk, 10);
    }
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(250, mf_preroll_count(&p));                 /* capped at 5 s (and by the memory) */
    TEST_ASSERT_TRUE(mf_preroll_pop(&p, &fr, out, sizeof(out), &len));
    TEST_ASSERT_EQUAL_UINT32(800 - mf_preroll_count(&p) - 1, fr);
}

/* ---------------------------------------------------------------- the memo gesture (plan 4, 8; priority 14) */

static uint64_t t_first_tap, t_second_tap;
static bool tap_speak_tap(uint64_t f)
{
    return (f >= t_first_tap && f < t_first_tap + 4) || (f >= t_second_tap && f < t_second_tap + 4);
}

static void test_tap_speak_tap_keeps_a_memo_from_the_first_press_and_marks_the_context(void)
{
    /* two minutes of talk, then a pocket of quiet, then the owner taps, says something, taps */
    ag_seg_t s[] = {{AG_QUIET, 20, -62, -28}, {AG_QUIET, 5, -62, 0}, {AG_QUIET, 3, -62, -22}, {AG_QUIET, 5, -62, 0}};
    mf_seg_t segs[16], memo;
    int n, ctx = 0;
    bool found = false;

    up();
    t_first_tap = 25 * 50 + 10;                    /* just before the voice starts again at 25.5 s... the press is the start */
    t_second_tap = 31 * 50;
    run(s, 4, tap_speak_tap, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_START]);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_MEMO_DISC]);
    mf_rec_stop(&rec, 40 * 1000);
    n = mf_store_list(&st, segs, 16);
    for (int i = 0; i < n; i++) {
        if (segs[i].klass == MF_CLASS_INSTRUCTION) {
            memo = segs[i];
            found = true;
        } else if (segs[i].klass == MF_CLASS_CONTEXT) {
            ctx++;
        }
    }
    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_EQUAL_INT(MF_LANE_MEMO, memo.lane);
    TEST_ASSERT_TRUE(memo.flags & MF_SEGF_HAS_MEMO);
    TEST_ASSERT_EQUAL_UINT64(t_first_tap * 20, memo.start.mono_ms);                /* buffering starts at the first press edge */
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64((t_second_tap - t_first_tap) * 20 - 100, memo.length_ms);
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(0, ctx, "the conversation just before it is marked context");
    TEST_ASSERT_TRUE(dev.memo_pending);                                           /* priority advertising begins */
    TEST_ASSERT_EQUAL_INT(1, pulses[MF_PULSE_SHORT]);
    TEST_ASSERT_EQUAL_INT(1, pulses[MF_PULSE_DOUBLE]);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_PRIORITY, mf_dev_adv(&dev, 41 * 1000).phase);
}

static void test_a_memo_has_no_pre_roll(void)
{
    ag_seg_t s[] = {{AG_QUIET, 8, -62, -26}, {AG_QUIET, 6, -62, -26}};
    mf_seg_t segs[8];
    uint8_t b[PKT];
    uint32_t first;

    up();
    t_first_tap = 9 * 50;
    t_second_tap = 12 * 50;
    run(s, 2, tap_speak_tap, 0);
    mf_rec_stop(&rec, 20000);
    int n = mf_store_list(&st, segs, 8);

    for (int i = 0; i < n; i++) {
        if (segs[i].klass != MF_CLASS_INSTRUCTION) {
            continue;
        }
        TEST_ASSERT_EQUAL_INT((int)PKT, mf_store_read(&st, segs[i].rec, segs[i].seq, 4, b, PKT));
        memcpy(&first, b, 4);
        TEST_ASSERT_GREATER_OR_EQUAL_UINT32(t_first_tap, first);                  /* the first packet is the press frame, not earlier */
        return;
    }
    TEST_FAIL_MESSAGE("no memo");
}

static bool one_tap(uint64_t f)
{
    return f >= 100 && f < 104;
}

static void test_a_capture_with_no_speech_in_five_seconds_is_discarded_with_a_long_pulse(void)
{
    ag_seg_t s[] = {{AG_QUIET, 30, -62, 0}};
    mf_seg_t segs[8];

    up();
    run(s, 1, one_tap, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_START]);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_DISC]);
    TEST_ASSERT_EQUAL_UINT64(100 + 250, first_ev[EV_MEMO_DISC]);                  /* 5 s after the press */
    TEST_ASSERT_EQUAL_INT(1, pulses[MF_PULSE_LONG]);
    TEST_ASSERT_FALSE(dev.memo_pending);
    for (int i = 0, n = mf_store_list(&st, segs, 8); i < n; i++) {
        TEST_ASSERT_FALSE(segs[i].klass == MF_CLASS_INSTRUCTION && !(segs[i].flags & MF_SEGF_DROPPED));
    }
}

static void test_a_capture_that_is_never_stopped_ends_at_sixty_seconds_and_is_kept(void)
{
    ag_seg_t s[] = {{AG_QUIET, 100, -62, -26}};

    up();
    run(s, 1, one_tap, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_EQUAL_UINT64(100 + 60 * 50, first_ev[EV_MEMO_KEPT]);
    TEST_ASSERT_TRUE(dev.memo_pending);
}

/* ---------------------------------------------------------------- press patterns, silence end, cues, listen */

typedef struct {
    uint64_t on, off;
} press_t;
static press_t presses[6];
static int npresses;

static bool pressed(uint64_t f)
{
    for (int i = 0; i < npresses; i++) {
        if (f >= presses[i].on && f < presses[i].off) {
            return true;
        }
    }
    return false;
}

static void press_list(int n, const press_t *p)
{
    npresses = n;
    memcpy(presses, p, (size_t)n * sizeof(press_t));
}

static void buttons(void)
{
    mf_buttons_default(&dev.policy.buttons);
}

/* The memo lane's one segment in the store (the newest), or a test failure. */
static mf_seg_t the_memo(void)
{
    mf_seg_t segs[16], memo = {0};
    bool found = false;

    for (int i = 0, n = mf_store_list(&st, segs, 16); i < n; i++) {
        if (segs[i].lane == MF_LANE_MEMO && !(segs[i].flags & MF_SEGF_DROPPED)) {
            memo = segs[i];
            found = true;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(found, "no memo lane segment");
    return memo;
}

static void test_a_double_press_is_an_ask_with_its_cue_and_its_marks(void)
{
    ag_seg_t s[] = {{AG_QUIET, 4, -62, -26}, {AG_QUIET, 8, -62, 0}};
    press_t p[] = {{25, 28}, {37, 40}};                                            /* 240 ms apart */
    mf_store_t again;
    mf_seg_t memo, segs[16];

    use_ind = &ind_cue;
    up();
    press_list(2, p);
    run(s, 2, pressed, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_DOUBLE]);
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_ASK_START]);
    TEST_ASSERT_EQUAL_INT(0, cues[MF_CUE_MEMO_START]);
    TEST_ASSERT_EQUAL_UINT64(37, cue_at[MF_CUE_ASK_START]);                        /* with no third press to wait for, at the second press */
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_KEPT]);
    /* it ends 1.5 s of silence and a 300 ms confirm after the last word (the clip's 4 s of the stretch, give or take a word) */
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(3 * 50 + 90 + 10, first_ev[EV_MEMO_KEPT]);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(4 * 50 + 120, first_ev[EV_MEMO_KEPT]);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, cues[MF_CUE_NOT_SENT], "no relay holds the device, so the Ask cannot be answered");
    TEST_ASSERT_EQUAL_INT(0, cues[MF_CUE_END_OF_TURN]);
    TEST_ASSERT_FALSE(dev.capturing);
    memo = the_memo();
    TEST_ASSERT_EQUAL_UINT8(MF_PRESS_DOUBLE, memo.voice.press);
    TEST_ASSERT_EQUAL_STRING("ask", memo.voice.action);
    TEST_ASSERT_EQUAL_UINT8(1, memo.voice.nmarks);
    TEST_ASSERT_EQUAL_UINT32(12 * 20, memo.voice.marks[0].at_ms);                  /* the cue sounds 240 ms into the segment */
    TEST_ASSERT_GREATER_THAN_UINT32(300, memo.voice.marks[0].len_ms);
    /* the fields are on the card: a new mount reads them back */
    mf_store_init(&again, &card.hw, "dk2-0001", &cfg);
    TEST_ASSERT_EQUAL_INT(0, mf_store_mount(&again));
    for (int i = 0, n = mf_store_list(&again, segs, 16); i < n; i++) {
        if (segs[i].rec == memo.rec && segs[i].lane == MF_LANE_MEMO) {
            TEST_ASSERT_EQUAL_UINT8(MF_PRESS_DOUBLE, segs[i].voice.press);
            TEST_ASSERT_EQUAL_STRING("ask", segs[i].voice.action);
            TEST_ASSERT_EQUAL_UINT32(memo.voice.marks[0].at_ms, segs[i].voice.marks[0].at_ms);
        }
    }
}

static void test_an_ask_that_a_relay_can_hear_ends_with_the_end_of_turn_cue(void)
{
    ag_seg_t s[] = {{AG_QUIET, 4, -62, -26}, {AG_QUIET, 8, -62, 0}};
    press_t p[] = {{25, 28}, {37, 40}};

    use_ind = &ind_cue;
    up();
    strcpy(dev.held_by, "relay-1");
    press_list(2, p);
    run(s, 2, pressed, 0);
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_END_OF_TURN]);
    TEST_ASSERT_EQUAL_INT(0, cues[MF_CUE_NOT_SENT]);
}

static void test_a_single_press_is_a_memo_after_the_tap_window_and_a_press_ends_it(void)
{
    ag_seg_t s[] = {{AG_QUIET, 8, -62, -26}};
    press_t p[] = {{25, 28}, {200, 203}};
    mf_seg_t memo;

    use_ind = &ind_cue;
    up();
    press_list(2, p);
    run(s, 1, pressed, 0);
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_MEMO_START]);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(48, cue_at[MF_CUE_MEMO_START]);            /* 400 ms after the release at frame 28 */
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(50, cue_at[MF_CUE_MEMO_START]);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_DOUBLE]);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_EQUAL_UINT64(200, first_ev[EV_MEMO_KEPT]);                         /* a Memo has no silence end: only the press */
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_END_OF_TURN]);
    memo = the_memo();
    TEST_ASSERT_EQUAL_UINT8(MF_PRESS_SINGLE, memo.voice.press);
    TEST_ASSERT_EQUAL_STRING("memo", memo.voice.action);
}

static void test_a_single_press_acts_at_once_when_no_other_pattern_is_on(void)
{
    ag_seg_t s[] = {{AG_QUIET, 4, -62, -26}};
    press_t p[] = {{25, 28}};

    use_ind = &ind_cue;
    up();
    buttons();
    strcpy(dev.policy.buttons.press[MF_PRESS_DOUBLE - 1].action, "off");
    press_list(1, p);
    run(s, 1, pressed, 0);
    TEST_ASSERT_EQUAL_UINT64(25, cue_at[MF_CUE_MEMO_START]);                       /* nothing to wait for: the cue sounds at the press itself */
}

static void test_a_triple_press_is_decided_at_the_third_press(void)
{
    ag_seg_t s[] = {{AG_QUIET, 8, -62, -26}};
    press_t p[] = {{25, 28}, {35, 38}, {45, 48}};
    mf_seg_t memo;

    use_ind = &ind_cue;
    up();
    buttons();
    strcpy(dev.policy.buttons.press[MF_PRESS_TRIPLE - 1].action, "note");
    dev.policy.buttons.press[MF_PRESS_TRIPLE - 1].cue = MF_CUE_MEMO_START;
    press_list(3, p);
    run(s, 1, pressed, 0);
    TEST_ASSERT_EQUAL_INT(0, cues[MF_CUE_ASK_START]);                              /* the second press waited, because Triple is on */
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_MEMO_START]);
    TEST_ASSERT_EQUAL_UINT64(45, cue_at[MF_CUE_MEMO_START]);
    mf_rec_stop(&rec, 9000);
    memo = the_memo();
    TEST_ASSERT_EQUAL_UINT8(MF_PRESS_TRIPLE, memo.voice.press);
    TEST_ASSERT_EQUAL_STRING("note", memo.voice.action);
}

static void test_a_pattern_that_is_off_drops_the_capture_with_the_nothing_heard_cue(void)
{
    ag_seg_t s[] = {{AG_QUIET, 8, -62, -26}};
    press_t p[] = {{25, 28}};
    mf_seg_t segs[8];

    use_ind = &ind_cue;
    up();
    buttons();
    strcpy(dev.policy.buttons.press[MF_PRESS_SINGLE - 1].action, "off");
    press_list(1, p);
    run(s, 1, pressed, 0);
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_NOTHING_HEARD]);
    TEST_ASSERT_EQUAL_INT(0, cues[MF_CUE_MEMO_START]);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_FALSE(dev.capturing);
    TEST_ASSERT_FALSE(dev.memo_pending);
    for (int i = 0, n = mf_store_list(&st, segs, 8); i < n; i++) {
        TEST_ASSERT_FALSE(segs[i].klass == MF_CLASS_INSTRUCTION && !(segs[i].flags & MF_SEGF_DROPPED));
    }
}

static void test_a_hold_is_push_to_talk_when_the_map_has_one(void)
{
    ag_seg_t s[] = {{AG_QUIET, 8, -62, -26}};
    press_t p[] = {{25, 125}};
    mf_seg_t memo;

    use_ind = &ind_cue;
    up();
    buttons();
    strcpy(dev.policy.buttons.press[MF_PRESS_HOLD - 1].action, "memo");
    dev.policy.buttons.press[MF_PRESS_HOLD - 1].cue = MF_CUE_MEMO_START;
    press_list(1, p);
    run(s, 1, pressed, 0);
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_MEMO_START]);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(25 + 30, cue_at[MF_CUE_MEMO_START]);       /* 600 ms held */
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(25 + 31, cue_at[MF_CUE_MEMO_START]);
    TEST_ASSERT_EQUAL_UINT64(125, first_ev[EV_MEMO_KEPT]);                         /* ends on release */
    memo = the_memo();
    TEST_ASSERT_EQUAL_UINT8(MF_PRESS_HOLD, memo.voice.press);
}

static void test_a_pause_that_is_shorter_than_the_wait_does_not_end_an_ask(void)
{
    /* 2 s of speech, 1.2 s of silence, 3 s of speech, then silence: the turn ends after the second part, not the first */
    ag_seg_t s[] = {{AG_QUIET, 2, -62, -26}, {AG_QUIET, 1.2, -62, 0}, {AG_QUIET, 3, -62, -26}, {AG_QUIET, 8, -62, 0}};
    press_t p[] = {{5, 8}, {17, 20}};

    use_ind = &ind_cue;
    up();
    press_list(2, p);
    run(s, 4, pressed, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_GREATER_THAN_UINT64((2 + 1.2 + 3) * 50, first_ev[EV_MEMO_KEPT]);
}

static void test_silence_cannot_end_a_turn_before_half_a_second_of_speech(void)
{
    ag_seg_t s[] = {{AG_QUIET, 0.7, -62, -26}, {AG_QUIET, 10, -62, 0}};            /* about 19 voiced frames: speech, but under 0.5 s */
    press_t p[] = {{5, 8}, {17, 20}};

    use_ind = &ind_cue;
    up();
    press_list(2, p);
    run(s, 2, pressed, 0);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_START]);
}

static void test_a_capture_that_ends_in_nothing_heard_plays_that_cue(void)
{
    ag_seg_t s[] = {{AG_QUIET, 30, -62, 0}};
    press_t p[] = {{100, 103}, {112, 115}};

    use_ind = &ind_cue;
    up();
    press_list(2, p);
    run(s, 1, pressed, 0);
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_NOTHING_HEARD]);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_FALSE(dev.memo_pending);
}

static void test_a_listen_with_no_speech_times_out_silently_and_says_so(void)
{
    ag_seg_t s[] = {{AG_QUIET, 10, -62, 0}};
    mf_cmd_t c;
    char note[160];
    int n;

    use_ind = &ind_cue;
    up();
    memset(&c, 0, sizeof(c));
    c.kind = MF_CMD_LISTEN;
    strcpy(c.listen.thread_id, "t1");
    strcpy(c.listen.action, "ask");
    c.listen.wait_s = 3;
    n = mf_rec_listen(&rec, &c, 0, note, sizeof(note));
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_NOT_NULL(strstr(note, "\"note\":\"started\""));
    TEST_ASSERT_TRUE(dev.capturing);
    run(s, 1, NULL, 0);
    for (int k = 0; k < MF_CUE_COUNT; k++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cues[k], "a listen makes no cue, at the start or at the timeout");
    }
    TEST_ASSERT_TRUE(dev.listen_note.pending);
    TEST_ASSERT_EQUAL_UINT8(MF_LISTEN_TIMEOUT, dev.listen_note.note.state);
    TEST_ASSERT_EQUAL_STRING("t1", dev.listen_note.note.thread_id);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(150, first_ev[EV_MEMO_DISC]);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(151, first_ev[EV_MEMO_DISC]);
    TEST_ASSERT_FALSE(dev.capturing);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_MEMO_KEPT]);
    n = mf_dev_take_note_json(&dev, note, sizeof(note));
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"listen\",\"note\":\"timeout\",\"thread_id\":\"t1\"}", note);
}

static void test_a_listen_turn_is_kept_with_its_thread_and_ends_on_silence(void)
{
    ag_seg_t s[] = {{AG_QUIET, 1, -62, 0}, {AG_QUIET, 4, -62, -26}, {AG_QUIET, 8, -62, 0}};
    mf_cmd_t c;
    char note[160];
    mf_seg_t memo;

    use_ind = &ind_cue;
    up();
    strcpy(dev.held_by, "relay-1");
    memset(&c, 0, sizeof(c));
    c.kind = MF_CMD_LISTEN;
    strcpy(c.listen.thread_id, "t7");
    strcpy(c.listen.action, "ask");
    c.listen.wait_s = 8;
    c.listen.turn = 2;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_rec_listen(&rec, &c, 0, note, sizeof(note)));
    run(s, 3, NULL, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_FALSE(dev.listen_note.pending);
    TEST_ASSERT_EQUAL_INT(0, cues[MF_CUE_ASK_START]);
    TEST_ASSERT_EQUAL_INT(1, cues[MF_CUE_END_OF_TURN]);
    memo = the_memo();
    TEST_ASSERT_EQUAL_STRING("t7", memo.voice.thread_id);
    TEST_ASSERT_EQUAL_UINT16(2, memo.voice.turn);
    TEST_ASSERT_EQUAL_STRING("ask", memo.voice.action);
    TEST_ASSERT_EQUAL_UINT8(0, memo.voice.press);
}

static void test_a_press_during_a_listen_before_anyone_spoke_stops_it(void)
{
    ag_seg_t s[] = {{AG_QUIET, 6, -62, 0}};
    press_t p[] = {{50, 53}};
    mf_cmd_t c;
    char note[160];

    use_ind = &ind_cue;
    up();
    memset(&c, 0, sizeof(c));
    c.kind = MF_CMD_LISTEN;
    strcpy(c.listen.thread_id, "t1");
    strcpy(c.listen.action, "ask");
    c.listen.wait_s = 20;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_rec_listen(&rec, &c, 0, note, sizeof(note)));
    press_list(1, p);
    run(s, 1, pressed, 0);
    TEST_ASSERT_TRUE(dev.listen_note.pending);
    TEST_ASSERT_EQUAL_UINT8(MF_LISTEN_STOPPED, dev.listen_note.note.state);
    TEST_ASSERT_EQUAL_UINT8(MF_LISTEN_R_BUTTON, dev.listen_note.note.reason);
    TEST_ASSERT_EQUAL_INT(0, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_EQUAL_INT(0, cues[MF_CUE_NOTHING_HEARD]);
}

static void test_a_listen_is_refused_while_the_microphone_is_busy_or_the_cell_is_low(void)
{
    mf_cmd_t c;
    char note[160];

    up();
    memset(&c, 0, sizeof(c));
    c.kind = MF_CMD_LISTEN;
    strcpy(c.listen.thread_id, "t1");
    strcpy(c.listen.action, "ask");
    c.listen.wait_s = 5;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_rec_listen(&rec, &c, 0, note, sizeof(note)));
    TEST_ASSERT_NOT_NULL(strstr(note, "started"));
    TEST_ASSERT_GREATER_THAN_INT(0, mf_rec_listen(&rec, &c, 0, note, sizeof(note)));
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"listen\",\"note\":\"refused\",\"reason\":\"busy\",\"thread_id\":\"t1\"}", note);
    sim_free(&card);
    up();
    dev.battery_pct = MF_CAPTURE_MIN_BATT_PCT;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_rec_listen(&rec, &c, 0, note, sizeof(note)));
    TEST_ASSERT_NOT_NULL(strstr(note, "low_battery"));
}

static void test_the_advertisement_says_a_capture_is_running_only_while_one_is(void)
{
    ag_seg_t s[] = {{AG_QUIET, 4, -62, -26}, {AG_QUIET, 8, -62, 0}};
    press_t p[] = {{25, 28}, {37, 40}};
    int16_t pcm[MF_FRAME_SAMPLES];
    uint8_t mfg[MF_ADV_MFG_LEN];
    bool seen = false;
    uint64_t f = 0;

    use_ind = &ind_cue;
    up();
    press_list(2, p);
    TEST_ASSERT_TRUE(ag_init(&ag, s, 2, 12345));
    mf_dev_adv_mfg(&dev, mfg);
    TEST_ASSERT_NOT_EQUAL_UINT8(MF_ADV_RANK_CAPTURING, mfg[6]);
    while (ag_next(&ag, pcm)) {
        cur_frame = f;
        (void)mf_rec_frame(&rec, pcm, pressed(f), f * MF_VAD_FRAME_MS);
        mf_dev_adv_mfg(&dev, mfg);
        if (f == 100) {
            TEST_ASSERT_EQUAL_UINT8(MF_ADV_RANK_CAPTURING, mfg[6]);
            seen = true;
        }
        f++;
    }
    TEST_ASSERT_TRUE(seen);
    mf_dev_adv_mfg(&dev, mfg);
    TEST_ASSERT_NOT_EQUAL_UINT8(MF_ADV_RANK_CAPTURING, mfg[6]);
}

static void test_a_cue_without_the_hook_falls_back_to_the_nearest_pulse(void)
{
    up();
    mf_rec_cue(&rec, MF_CUE_ASK_START);
    mf_rec_cue(&rec, MF_CUE_NOTHING_HEARD);
    mf_rec_cue(&rec, MF_CUE_PROCESSING);
    TEST_ASSERT_EQUAL_INT(1, pulses[MF_PULSE_DOUBLE]);
    TEST_ASSERT_EQUAL_INT(1, pulses[MF_PULSE_LONG]);
    TEST_ASSERT_EQUAL_INT(0, pulses[MF_PULSE_SHORT]);
}

static bool held(uint64_t f)
{
    return f >= 600 && f < 700;
}

static void test_hold_is_a_setting_and_records_only_while_held(void)
{
    ag_seg_t s[] = {{AG_QUIET, 10, -62, 0}, {AG_QUIET, 12, -62, -26}};

    up();
    dev.policy.ptt.gesture = MF_MEMO_GESTURE_PTT;
    run(s, 2, held, 0);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_START]);
    TEST_ASSERT_EQUAL_UINT64(600, first_ev[EV_MEMO_START]);
    TEST_ASSERT_EQUAL_INT(1, ev_count[EV_MEMO_KEPT]);
    TEST_ASSERT_EQUAL_UINT64(700, first_ev[EV_MEMO_KEPT]);                         /* released at 700 */
}

static void test_the_ambient_segment_is_sealed_at_the_press_and_carries_the_span(void)
{
    ag_seg_t s[] = {{AG_QUIET, 5, -62, 0}, {AG_QUIET, 30, -62, -26}};
    mf_seg_t segs[16];
    int spans = 0, sealed_before = 0;

    up();
    t_first_tap = 15 * 50;
    t_second_tap = 19 * 50;
    run(s, 2, tap_speak_tap, 0);
    mf_rec_stop(&rec, 40000);
    for (int i = 0, n = mf_store_list(&st, segs, 16); i < n; i++) {
        if (segs[i].lane != MF_LANE_AMBIENT) {
            continue;
        }
        if (segs[i].flags & MF_SEGF_HAS_SPAN) {
            spans++;
            TEST_ASSERT_GREATER_THAN_UINT32(0, segs[i].span_end_ms - segs[i].span_start_ms);
        }
        if (segs[i].start.mono_ms + segs[i].length_ms <= t_first_tap * 20) {
            sealed_before++;
        }
    }
    TEST_ASSERT_GREATER_THAN_INT(0, sealed_before);
    TEST_ASSERT_GREATER_THAN_INT(0, spans);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_speech_in_a_quiet_room_starts_a_recording_within_a_second_of_the_first_word);
    RUN_TEST(test_a_quiet_room_alone_never_triggers);
    RUN_TEST(test_steady_traffic_and_a_car_do_not_hold_the_detector_open);
    RUN_TEST(test_speech_still_stands_out_over_traffic_and_in_a_car);
    RUN_TEST(test_walking_from_a_quiet_room_into_a_street_triggers_briefly_then_settles);
    RUN_TEST(test_recording_stops_after_the_hangover_and_a_pause_inside_it_does_not_split);
    RUN_TEST(test_the_pre_roll_keeps_the_first_words);
    RUN_TEST(test_the_pre_roll_can_be_one_to_five_seconds);
    RUN_TEST(test_tap_speak_tap_keeps_a_memo_from_the_first_press_and_marks_the_context);
    RUN_TEST(test_a_memo_has_no_pre_roll);
    RUN_TEST(test_a_capture_with_no_speech_in_five_seconds_is_discarded_with_a_long_pulse);
    RUN_TEST(test_a_capture_that_is_never_stopped_ends_at_sixty_seconds_and_is_kept);
    RUN_TEST(test_a_double_press_is_an_ask_with_its_cue_and_its_marks);
    RUN_TEST(test_an_ask_that_a_relay_can_hear_ends_with_the_end_of_turn_cue);
    RUN_TEST(test_a_single_press_is_a_memo_after_the_tap_window_and_a_press_ends_it);
    RUN_TEST(test_a_single_press_acts_at_once_when_no_other_pattern_is_on);
    RUN_TEST(test_a_triple_press_is_decided_at_the_third_press);
    RUN_TEST(test_a_pattern_that_is_off_drops_the_capture_with_the_nothing_heard_cue);
    RUN_TEST(test_a_hold_is_push_to_talk_when_the_map_has_one);
    RUN_TEST(test_a_pause_that_is_shorter_than_the_wait_does_not_end_an_ask);
    RUN_TEST(test_silence_cannot_end_a_turn_before_half_a_second_of_speech);
    RUN_TEST(test_a_capture_that_ends_in_nothing_heard_plays_that_cue);
    RUN_TEST(test_a_listen_with_no_speech_times_out_silently_and_says_so);
    RUN_TEST(test_a_listen_turn_is_kept_with_its_thread_and_ends_on_silence);
    RUN_TEST(test_a_press_during_a_listen_before_anyone_spoke_stops_it);
    RUN_TEST(test_a_listen_is_refused_while_the_microphone_is_busy_or_the_cell_is_low);
    RUN_TEST(test_the_advertisement_says_a_capture_is_running_only_while_one_is);
    RUN_TEST(test_a_cue_without_the_hook_falls_back_to_the_nearest_pulse);
    RUN_TEST(test_hold_is_a_setting_and_records_only_while_held);
    RUN_TEST(test_the_ambient_segment_is_sealed_at_the_press_and_carries_the_span);
    return UNITY_END();
}
