/* the capture command on the device (docs/protocol-capture.md). A relay starts and stops a recording of the microphone that is not the
 * detector's: class meeting, the recording number the server chose, the normal anchors. What is checked here: the command and its answers, the segments it
 * leaves, how it ends (max_s, a low cell, a full card, a long press, power off), what the button still does while it runs, and that a lost relay changes
 * nothing. Time is a fake clock of 20 ms frames and the audio is the shared recording of speech. Nothing here proves the button feel or the battery
 * numbers on a board. */
#include <stdio.h>
#include <string.h>

#include "audiogen.h"
#include "fixture.h"
#include "mf_rec.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

#define PKT 80u
#define WALL0 1700000000000ull

static simcard_t card;
static mf_store_t st;
static mf_dev_t dev;
static mf_rec_t rec;
static ag_t ag;
static uint8_t pre_buf[64 * 1024];
static uint32_t enc_n;
static int pulses[3];
static uint64_t F;                                  /* the next frame; the clock is F * 20 ms */
static uint32_t EV;                                 /* event bits seen since the last reset */
static char ANS[1024];
static mf_cmd_t C;
static mf_store_cfg_t cfg = {.memo_bytes = 2 * 1024 * 1024, .slot_bytes = 64 * 1024};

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

static void pulse(void *ctx, mf_pulse_t k)
{
    (void)ctx;
    pulses[k]++;
}

static const mf_indicators_t ind = {.pulse = pulse};

static uint64_t now(void)
{
    return F * MF_VAD_FRAME_MS;
}

/* A recorder on a card of `sectors` with a segment of 30 s, speech all the time, and a relay that corrected the clock. */
static void up_card(uint64_t sectors)
{
    static const char set_time[] = "{\"cmd\":\"set_time\",\"wall_ms\":1700000000000}";

    mf_capability_t cap = mf_cap_dk2;
    mf_rec_cfg_t rc = {.dev = &dev, .ind = &ind, .encode = enc, .preroll_buf = pre_buf, .preroll_cap = sizeof(pre_buf), .segment_s = 30};
    ag_seg_t scene[] = {{AG_QUIET, 1000, -62, -28}};

    memset(pulses, 0, sizeof(pulses));
    enc_n = 0;
    F = 0;
    EV = 0;
    sim_init(&card, sectors);
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    mf_store_mount(&st);
    mf_store_format(&st);
    strcpy(cap.device_id, "dk2-0001");
    mf_dev_init(&dev, &st, &cap, 0);
    mf_rec_init(&rec, &rc);
    TEST_ASSERT_TRUE(ag_init(&ag, scene, 1, 777));
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(set_time, (int)strlen(set_time), &C));
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &C, 0));
}

static void up(void)
{
    up_card(40000);
}

void setUp(void)
{
    cfg = (mf_store_cfg_t){.memo_bytes = 2 * 1024 * 1024, .slot_bytes = 64 * 1024};
}

void tearDown(void)
{
    ag_free(&ag);
    sim_free(&card);
}

typedef bool (*btn_fn)(uint64_t frame);

/* Run `n` frames, with the button as `btn` says (NULL: up). */
static void play(uint64_t n, btn_fn btn)
{
    int16_t pcm[MF_FRAME_SAMPLES];

    for (uint64_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(ag_next(&ag, pcm));
        EV |= mf_rec_frame(&rec, pcm, btn ? btn(F) : false, now());
        F++;
    }
}

static void seconds(uint32_t s)
{
    play((uint64_t)s * 50u, NULL);
}

/* Send a command between two frames, as the application does, and return the answer. */
static const char *send(const char *json)
{
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(json, (int)strlen(json), &C));
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &C, now()));
    TEST_ASSERT_GREATER_THAN_INT(0, mf_rec_capture(&rec, &C, now(), ANS, sizeof(ANS)));
    return ANS;
}

static void hold(const char *relay)
{
    char a[1024], b[1024];

    TEST_ASSERT_EQUAL_INT(0, mf_dev_connect(&dev, relay, now(), a, sizeof(a), b, sizeof(b)));
}

typedef struct {
    int n, meeting, instruction, context, normal, open, with_anchor, with_span, recovered;
    uint64_t length_ms;                             /* of the segments of recording 9 */
    uint32_t first_seq, last_seq;
} census_t;

static census_t census(uint32_t only_rec)
{
    mf_seg_t segs[64];
    census_t c = {.first_seq = UINT32_MAX};
    int n = mf_store_list(&st, segs, 64);

    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, n);
    for (int i = 0; i < n; i++) {
        const mf_seg_t *g = &segs[i];

        if (g->flags & MF_SEGF_DROPPED) {
            continue;
        }
        c.n++;
        c.meeting += g->klass == MF_CLASS_MEETING;
        c.instruction += g->klass == MF_CLASS_INSTRUCTION;
        c.context += g->klass == MF_CLASS_CONTEXT;
        c.normal += g->klass == MF_CLASS_NORMAL;
        c.open += g->klass == MF_CLASS_MEETING && (g->flags & MF_SEGF_OPEN) != 0;     /* of the meeting only: speech starts an ordinary recording again */
        c.recovered += (g->flags & MF_SEGF_RECOVERED) != 0;
        if (g->rec == only_rec) {
            c.with_anchor += (g->flags & MF_SEGF_HAS_ANCHOR) != 0;
            c.with_span += (g->flags & MF_SEGF_HAS_SPAN) != 0;
            c.length_ms += g->length_ms;
            c.first_seq = g->seq < c.first_seq ? g->seq : c.first_seq;
            c.last_seq = g->seq > c.last_seq ? g->seq : c.last_seq;
        }
    }
    return c;
}

/* ---------------------------------------------------------------- the command and what it leaves */

static void test_a_start_records_meeting_segments_with_the_server_s_recording_id_and_the_anchors(void)
{
    mf_seg_t segs[64];
    char json[1024];
    int n, mine = 0;

    up();
    seconds(2);
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"max_s\":3600,\"note\":\"capture\",\"recording_id\":\"r9\",\"state\":\"started\"}",
                             send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}"));
    TEST_ASSERT_TRUE(dev.capture.active);
    TEST_ASSERT_TRUE(dev.recording);
    seconds(70);
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":70,\"note\":\"capture\",\"reason\":\"owner\",\"recording_id\":\"r9\",\"state\":\"stopped\"}",
                             send("{\"cmd\":\"capture\",\"on\":false}"));
    TEST_ASSERT_FALSE(dev.capture.active);

    census_t c = census(9);

    TEST_ASSERT_EQUAL_INT(3, c.meeting);                                           /* 30 s, 30 s and the last 10 s */
    TEST_ASSERT_EQUAL_INT(3, c.with_anchor);
    TEST_ASSERT_EQUAL_UINT32(0, c.first_seq);
    TEST_ASSERT_EQUAL_UINT32(2, c.last_seq);
    TEST_ASSERT_INT_WITHIN(60, 70000, (int)c.length_ms);                           /* the whole capture, with no pre-roll and no hole */
    TEST_ASSERT_EQUAL_INT(0, c.open);
    n = mf_store_list(&st, segs, 64);
    for (int i = 0; i < n; i++) {
        if (segs[i].klass != MF_CLASS_MEETING) {
            continue;
        }
        mine++;
        TEST_ASSERT_EQUAL_UINT32(9, segs[i].rec);
        TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, segs[i].rec, segs[i].seq));
        TEST_ASSERT_EQUAL_UINT64(WALL0 + segs[i].start.mono_ms, segs[i].wall_start_ms);    /* the anchor is the corrected wall clock of the first packet */
        TEST_ASSERT_GREATER_THAN_INT(0, mf_segment_json("dk2-0001", &segs[i], json, sizeof(json)));
        TEST_ASSERT_NOT_NULL(strstr(json, "\"class\":\"meeting\""));
        TEST_ASSERT_NOT_NULL(strstr(json, "\"recording_id\":\"r9\""));
        TEST_ASSERT_NOT_NULL(strstr(json, "\"wall_start_ms\":"));
    }
    TEST_ASSERT_EQUAL_INT(3, mine);
}

static void test_the_normal_recording_goes_on_after_a_capture_with_its_own_numbers(void)
{
    mf_seg_t segs[64];
    uint32_t amb_rec = 0, amb_after = 0;
    int n;

    up();
    seconds(5);
    n = mf_store_list(&st, segs, 64);                                                /* speech started an ordinary recording */
    TEST_ASSERT_EQUAL_INT(1, n);
    TEST_ASSERT_EQUAL_UINT8(MF_CLASS_NORMAL, segs[0].klass);
    amb_rec = segs[0].rec;
    send("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r40\"}");
    seconds(10);
    send("{\"cmd\":\"capture\",\"on\":false}");
    seconds(5);
    mf_rec_stop(&rec, now());
    n = mf_store_list(&st, segs, 64);
    for (int i = 0; i < n; i++) {
        if (segs[i].klass == MF_CLASS_NORMAL && segs[i].seq > 0) {
            amb_after = segs[i].rec;
        }
    }
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(amb_rec, amb_after, "the ordinary recording carries on as it was, not under the server's number");
    TEST_ASSERT_GREATER_THAN_UINT32_MESSAGE(40, rec.next_rec, "the device's own numbers stay above the server's");
}

static void test_a_repeated_start_changes_nothing_and_a_second_recording_is_refused(void)
{
    census_t before, after;

    up();
    seconds(1);
    send("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r9\"}");
    seconds(10);
    before = census(9);
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":10,\"max_s\":600,\"note\":\"capture\",\"recording_id\":\"r9\",\"state\":\"started\"}",
                             send("{\"cmd\":\"capture\",\"max_s\":999,\"on\":true,\"recording_id\":\"r9\"}"));
    after = census(9);
    TEST_ASSERT_EQUAL_INT(before.n, after.n);
    TEST_ASSERT_EQUAL_UINT32(600, dev.capture.max_s);                                /* the first command's length stands */
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"busy\",\"recording_id\":\"r10\",\"state\":\"refused\"}",
                             send("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r10\"}"));
    TEST_ASSERT_EQUAL_UINT32(9, dev.capture.rec);
    TEST_ASSERT_TRUE(dev.capture.active);
}

static void test_a_stop_when_nothing_runs_is_answered_and_a_recording_the_device_holds_is_refused(void)
{
    up();
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"owner\",\"state\":\"stopped\"}",
                             send("{\"cmd\":\"capture\",\"on\":false}"));
    seconds(5);                                                                      /* an ordinary recording r1 now exists */
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"recording_id_in_use\",\"recording_id\":\"r1\",\"state\":\"refused\"}",
                             send("{\"cmd\":\"capture\",\"max_s\":60,\"on\":true,\"recording_id\":\"r1\"}"));
    TEST_ASSERT_FALSE(dev.capture.active);
}

static void test_the_status_shows_a_running_capture_and_only_then(void)
{
    char json[1024];

    up();
    seconds(1);
    mf_dev_status(&dev, now(), json, sizeof(json));
    TEST_ASSERT_NULL(strstr(json, "\"capture\""));
    send("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r9\"}");
    seconds(5);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_status(&dev, now(), json, sizeof(json)));
    TEST_ASSERT_NOT_NULL(strstr(json, "\"capture\":{\"elapsed_s\":5,\"max_s\":600,\"recording_id\":\"r9\"}"));
    TEST_ASSERT_NOT_NULL(strstr(json, "\"recording\":true"));
    send("{\"cmd\":\"capture\",\"on\":false}");
    mf_dev_status(&dev, now(), json, sizeof(json));
    TEST_ASSERT_NULL(strstr(json, "\"capture\""));
}

/* ---------------------------------------------------------------- how it ends by itself */

static void test_it_stops_by_itself_at_max_s_and_tells_the_relay(void)
{
    census_t c;
    char note[1024];

    up();
    hold("relay-a");
    seconds(1);
    send("{\"cmd\":\"capture\",\"max_s\":20,\"on\":true,\"recording_id\":\"r9\"}");
    EV = 0;
    seconds(25);
    TEST_ASSERT_TRUE(EV & MF_EV_CAPTURE_STOPPED);
    TEST_ASSERT_FALSE(dev.capture.active);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"device\",\"elapsed_s\":20,\"note\":\"capture\",\"reason\":\"max_length\",\"recording_id\":\"r9\",\"state\":\"stopped\"}", note);
    TEST_ASSERT_EQUAL_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));      /* said once */
    c = census(9);
    TEST_ASSERT_INT_WITHIN(60, 20000, (int)c.length_ms);
    TEST_ASSERT_EQUAL_INT(0, c.open);
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(0, c.normal, "the ordinary recording went on after it");
}

static void test_a_low_cell_ends_it_and_refuses_a_start_unless_the_cable_is_in(void)
{
    char note[1024];

    up();
    hold("relay-a");
    dev.battery_pct = MF_CAPTURE_MIN_BATT_PCT;
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"low_battery\",\"recording_id\":\"r9\",\"state\":\"refused\"}",
                             send("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r9\"}"));
    dev.charging = true;
    TEST_ASSERT_NOT_NULL(strstr(send("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r9\"}"), "\"state\":\"started\""));
    seconds(5);
    TEST_ASSERT_TRUE_MESSAGE(dev.capture.active, "on the charger a low cell is no reason");
    dev.charging = false;
    dev.battery_pct = 40;
    seconds(5);
    TEST_ASSERT_TRUE(dev.capture.active);
    dev.battery_pct = MF_CAPTURE_MIN_BATT_PCT;
    seconds(1);
    TEST_ASSERT_FALSE(dev.capture.active);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"device\",\"elapsed_s\":10,\"note\":\"capture\",\"reason\":\"low_battery\",\"recording_id\":\"r9\",\"state\":\"stopped\"}", note);
    TEST_ASSERT_EQUAL_INT(1, pulses[MF_PULSE_LONG]);                                 /* the owner is told on the device */
    TEST_ASSERT_EQUAL_INT(0, census(9).open);
}

static void test_a_full_card_ends_it_by_the_stop_policy_and_the_audio_up_to_then_is_kept(void)
{
    census_t c;
    mf_seg_t segs[64];
    char note[1024];
    int n;

    cfg = (mf_store_cfg_t){.memo_bytes = 128 * 1024, .slot_bytes = 16 * 1024};
    up_card(2400);                                                                    /* about 1.2 MB: five minutes of this audio at most */
    hold("relay-a");
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    seconds(400);
    TEST_ASSERT_FALSE_MESSAGE(dev.capture.active, "the card filled before max_s");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"reason\":\"storage_full\""));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"state\":\"stopped\""));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"by\":\"device\""));
    c = census(9);
    TEST_ASSERT_GREATER_THAN_INT(0, c.meeting);
    TEST_ASSERT_EQUAL_INT(0, c.open);
    n = mf_store_list(&st, segs, 64);
    for (int i = 0; i < n; i++) {
        if (segs[i].klass == MF_CLASS_MEETING) {
            TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, segs[i].rec, segs[i].seq));
        }
    }
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"storage_full\",\"recording_id\":\"r12\",\"state\":\"refused\"}",
                             send("{\"cmd\":\"capture\",\"max_s\":60,\"on\":true,\"recording_id\":\"r12\"}"));
}

static void test_with_the_overwrite_policy_a_confirmed_meeting_makes_room_and_the_capture_goes_on(void)
{
    mf_seg_t segs[64];
    int n;

    cfg = (mf_store_cfg_t){.memo_bytes = 128 * 1024, .slot_bytes = 16 * 1024};
    up_card(2400);
    dev.policy.storage.on_full = MF_ON_FULL_OVERWRITE_CONFIRMED;
    mf_store_set_policy(&st, &dev.policy.storage);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    for (int minute = 0; minute < 8; minute++) {                                      /* eight minutes: more than the card holds */
        seconds(60);
        n = mf_store_list(&st, segs, 64);
        for (int i = 0; i < n; i++) {                                                 /* the server confirmed what it has read */
            if (segs[i].klass == MF_CLASS_MEETING && !(segs[i].flags & MF_SEGF_OPEN) && segs[i].state != MF_SEG_CONFIRMED) {
                TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&st, segs[i].rec, segs[i].seq, MF_SEG_SENT));
                TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&st, segs[i].rec, segs[i].seq, MF_SEG_CONFIRMED));
            }
        }
        mf_store_reclaim(&st);
    }
    TEST_ASSERT_TRUE_MESSAGE(dev.capture.active, "confirmed audio was overwritten, so the card never filled");
}

/* ---------------------------------------------------------------- the button */

static uint64_t t_first, t_second;

static bool tap_speak_tap(uint64_t f)
{
    return (f >= t_first && f < t_first + 5) || (f >= t_second && f < t_second + 5);
}

static void test_a_memo_gesture_during_a_capture_still_makes_a_memo_and_the_capture_goes_on(void)
{
    mf_seg_t segs[64];
    census_t c;
    int n;

    up();
    seconds(2);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    t_first = F + 250;
    t_second = F + 650;
    EV = 0;
    play(900, tap_speak_tap);
    TEST_ASSERT_TRUE(EV & MF_EV_MEMO_STARTED);
    TEST_ASSERT_TRUE(EV & MF_EV_MEMO_KEPT);
    TEST_ASSERT_TRUE_MESSAGE(dev.capture.active, "the memo did not end the meeting");
    TEST_ASSERT_TRUE(dev.memo_pending);                                              /* priority advertising for the memo, as always */
    send("{\"cmd\":\"capture\",\"on\":false}");
    c = census(9);
    TEST_ASSERT_EQUAL_INT(1, c.instruction);
    TEST_ASSERT_EQUAL_INT(0, c.context);                                             /* a meeting is not turned into a memo's context */
    TEST_ASSERT_GREATER_OR_EQUAL_INT_MESSAGE(2, c.meeting, "the segment in progress was sealed at the press and another went on");
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(0, c.with_span, "the segment written during the memo carries the span the server cuts");
    TEST_ASSERT_INT_WITHIN_MESSAGE(100, 18000, (int)c.length_ms, "no audio of the meeting is lost under the memo");
    n = mf_store_list(&st, segs, 64);
    for (int i = 0; i < n; i++) {
        if (segs[i].klass == MF_CLASS_INSTRUCTION) {
            TEST_ASSERT_EQUAL_UINT8(MF_LANE_MEMO, segs[i].lane);
            TEST_ASSERT_NOT_EQUAL_UINT32(9, segs[i].rec);
        }
    }
}

static bool long_press(uint64_t f)
{
    return f >= t_first && f < t_first + 200;                                         /* 4 s */
}

static void test_a_long_press_stops_the_capture_and_leaves_no_memo(void)
{
    char note[1024];
    census_t c;

    up();
    hold("relay-a");
    seconds(2);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    t_first = F + 100;
    EV = 0;
    play(100 + 140, long_press);                                                      /* 2.8 s into the press: not yet */
    TEST_ASSERT_TRUE(dev.capture.active);
    play(20, long_press);                                                             /* past 3 s */
    TEST_ASSERT_FALSE(dev.capture.active);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"reason\":\"button\""));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"elapsed_s\":5"));
    play(60, long_press);                                                             /* the press goes on, then ends */
    seconds(3);
    c = census(9);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.instruction, "the press that stopped the meeting is not a memo");
    TEST_ASSERT_FALSE(dev.memo_pending);
    TEST_ASSERT_EQUAL_INT(0, c.open);
    TEST_ASSERT_EQUAL_INT(1, pulses[MF_PULSE_DOUBLE]);
    TEST_ASSERT_EQUAL_INT(0, EV & MF_EV_MEMO_KEPT);
}

static void test_with_the_hold_gesture_the_button_is_the_memo_s_and_never_stops_the_capture(void)
{
    census_t c;

    up();
    dev.policy.ptt.gesture = MF_MEMO_GESTURE_PTT;
    seconds(2);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    t_first = F + 50;
    EV = 0;
    play(400, long_press);                                                            /* held 4 s */
    TEST_ASSERT_TRUE(dev.capture.active);
    TEST_ASSERT_TRUE(EV & MF_EV_MEMO_KEPT);
    c = census(9);
    TEST_ASSERT_EQUAL_INT(1, c.instruction);
}

static bool never_up(uint64_t f)
{
    (void)f;
    return true;
}

static void test_a_button_that_is_held_before_the_capture_starts_counts_from_its_press(void)
{
    up();
    seconds(1);
    play(1, never_up);                                                                /* the press is at this frame */
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    play(100, never_up);                                                              /* 2 s more: under 3 s since the press */
    TEST_ASSERT_TRUE(dev.capture.active);
    play(70, never_up);
    TEST_ASSERT_FALSE(dev.capture.active);
}

/* ---------------------------------------------------------------- the relay and power */

static void test_a_lost_relay_changes_nothing_and_the_meeting_is_offered_with_its_class_at_the_next_connection(void)
{
    mf_seg_t offer[MF_DEV_PULL];
    char json[1024], a[1024], b[1024];
    census_t c;
    int n, meeting = 0;

    up();
    dev.policy.upload.mode = MF_UPLOAD_IMMEDIATE;
    hold("relay-a");
    seconds(1);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    seconds(10);
    mf_dev_disconnect(&dev, now());
    seconds(75);                                                                      /* the link is gone for longer than two segments */
    TEST_ASSERT_TRUE(dev.capture.active);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, mf_dev_take_note_json(&dev, json, sizeof(json)), "no note is kept for a relay that is not there");
    c = census(9);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(3, c.meeting);
    TEST_ASSERT_EQUAL_INT(1, c.open);                                                 /* still being written */
    TEST_ASSERT_EQUAL_INT(0, mf_dev_connect(&dev, "relay-b", now(), a, sizeof(a), b, sizeof(b)));
    TEST_ASSERT_NOT_NULL(strstr(b, "\"capture\":{\"elapsed_s\":85,\"max_s\":3600,\"recording_id\":\"r9\"}"));    /* the new relay sees it in the status */
    n = mf_dev_pull(&dev, MF_PULL_CONNECT, now(), offer, MF_DEV_PULL);
    for (int i = 0; i < n; i++) {
        if (offer[i].klass == MF_CLASS_MEETING) {
            meeting++;
            TEST_ASSERT_GREATER_THAN_INT(0, mf_segment_json("dk2-0001", &offer[i], json, sizeof(json)));
            TEST_ASSERT_NOT_NULL(strstr(json, "\"class\":\"meeting\""));
            TEST_ASSERT_EQUAL_UINT8(MF_SEG_NEW, offer[i].state);
        }
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT_MESSAGE(2, meeting, "the closed segments of the meeting are offered, the open one is not");
    send("{\"cmd\":\"capture\",\"on\":false}");
}

static void test_meeting_segments_follow_the_upload_policy_like_the_normal_backlog(void)
{
    mf_seg_t offer[MF_DEV_PULL];
    int n, meeting = 0;

    up();
    dev.policy.upload.mode = MF_UPLOAD_MANUAL;
    seconds(1);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    seconds(40);
    send("{\"cmd\":\"capture\",\"on\":false}");
    n = mf_dev_pull(&dev, MF_PULL_LIVE, now(), offer, MF_DEV_PULL);
    for (int i = 0; i < n; i++) {
        meeting += offer[i].klass == MF_CLASS_MEETING;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, meeting, "a manual upload policy keeps the meeting until the owner syncs");
    n = mf_dev_pull(&dev, MF_PULL_MANUAL, now(), offer, MF_DEV_PULL);
    meeting = 0;
    for (int i = 0; i < n; i++) {
        meeting += offer[i].klass == MF_CLASS_MEETING;
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT(2, meeting);
}

static void test_power_off_closes_the_segment_cleanly_and_a_new_boot_finds_it_whole(void)
{
    mf_store_t again;
    mf_seg_t segs[64];
    char note[1024];
    int n, found = 0;

    up();
    hold("relay-a");
    seconds(1);
    send("{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}");
    seconds(12);
    mf_rec_stop(&rec, now());                                                         /* what the application does before it powers off */
    TEST_ASSERT_FALSE(dev.capture.active);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"reason\":\"power_off\""));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"elapsed_s\":12"));
    TEST_ASSERT_EQUAL_INT(0, census(9).open);
    TEST_ASSERT_EQUAL_INT(0, mf_store_sync(&st));
    sim_power_cut(&card, CUT_LOSE_ALL, 1);                                            /* the cell goes: only what reached the card stays */
    sim_power_on(&card);
    mf_store_init(&again, &card.hw, "dk2-0001", &cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&again));
    n = mf_store_list(&again, segs, 64);
    for (int i = 0; i < n; i++) {
        if (segs[i].rec == 9) {
            found++;
            TEST_ASSERT_EQUAL_UINT8(MF_CLASS_MEETING, segs[i].klass);
            TEST_ASSERT_FALSE_MESSAGE(segs[i].flags & MF_SEGF_RECOVERED, "closed by the recorder, not repaired by the mount");
            TEST_ASSERT_FALSE(segs[i].flags & MF_SEGF_OPEN);
            TEST_ASSERT_INT_WITHIN(60, 12000, (int)segs[i].length_ms);
            TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&again, segs[i].rec, segs[i].seq));
        }
    }
    TEST_ASSERT_EQUAL_INT(1, found);
}

static void test_without_a_card_the_start_is_refused_with_its_reason(void)
{
    up();
    st.mounted = false;
    st.state = MF_STORE_NO_STORAGE;
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"no_storage\",\"recording_id\":\"r9\",\"state\":\"refused\"}",
                             send("{\"cmd\":\"capture\",\"max_s\":60,\"on\":true,\"recording_id\":\"r9\"}"));
    TEST_ASSERT_FALSE(dev.capture.active);
    TEST_ASSERT_FALSE(rec.meet_active);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_start_records_meeting_segments_with_the_server_s_recording_id_and_the_anchors);
    RUN_TEST(test_the_normal_recording_goes_on_after_a_capture_with_its_own_numbers);
    RUN_TEST(test_a_repeated_start_changes_nothing_and_a_second_recording_is_refused);
    RUN_TEST(test_a_stop_when_nothing_runs_is_answered_and_a_recording_the_device_holds_is_refused);
    RUN_TEST(test_the_status_shows_a_running_capture_and_only_then);
    RUN_TEST(test_it_stops_by_itself_at_max_s_and_tells_the_relay);
    RUN_TEST(test_a_low_cell_ends_it_and_refuses_a_start_unless_the_cable_is_in);
    RUN_TEST(test_a_full_card_ends_it_by_the_stop_policy_and_the_audio_up_to_then_is_kept);
    RUN_TEST(test_with_the_overwrite_policy_a_confirmed_meeting_makes_room_and_the_capture_goes_on);
    RUN_TEST(test_a_memo_gesture_during_a_capture_still_makes_a_memo_and_the_capture_goes_on);
    RUN_TEST(test_a_long_press_stops_the_capture_and_leaves_no_memo);
    RUN_TEST(test_with_the_hold_gesture_the_button_is_the_memo_s_and_never_stops_the_capture);
    RUN_TEST(test_a_button_that_is_held_before_the_capture_starts_counts_from_its_press);
    RUN_TEST(test_a_lost_relay_changes_nothing_and_the_meeting_is_offered_with_its_class_at_the_next_connection);
    RUN_TEST(test_meeting_segments_follow_the_upload_policy_like_the_normal_backlog);
    RUN_TEST(test_power_off_closes_the_segment_cleanly_and_a_new_boot_finds_it_whole);
    RUN_TEST(test_without_a_card_the_start_is_refused_with_its_reason);
    return UNITY_END();
}
