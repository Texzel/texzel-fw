/* the wire of the voice Ask (docs/voice-ask-protocol.md). Every message the device writes is a fixture in tests/fixtures/voice_ask, byte for byte; every message it reads
 * is checked against the ranges of the spec. The fixtures are written by this repository (texzel-server) to adopt. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "mf_cue.h"
#include "mf_json.h"
#include "mf_proto.h"
#include "mf_store.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static char OUT[4096];
static mf_cmd_t C;

static void same_text(const char *fixture, int len)
{
    TEST_ASSERT_GREATER_THAN_INT(0, len);
    TEST_ASSERT_EQUAL_STRING(fixture_text(fixture), OUT);
}

static int parse_fixture(const char *name, mf_cmd_t *c)
{
    const char *t = fixture_text(name);

    return mf_cmd_parse(t, (int)strlen(t), c);
}

/* ---------------------------------------------------------------- the buttons map in the policy */

static void test_the_default_map_is_press_memo_double_ask_and_the_rest_off(void)
{
    mf_policy_t p;
    const mf_buttons_t *b;

    mf_policy_default(&p, 1);
    b = mf_buttons_of(&p);
    TEST_ASSERT_FALSE_MESSAGE(p.buttons.present, "a policy from a server that does not know buttons has no block of its own");
    TEST_ASSERT_EQUAL_STRING("memo", b->press[MF_PRESS_SINGLE - 1].action);
    TEST_ASSERT_EQUAL_UINT8(MF_CUE_MEMO_START, b->press[MF_PRESS_SINGLE - 1].cue);
    TEST_ASSERT_EQUAL_UINT16(0, b->press[MF_PRESS_SINGLE - 1].silence_end_ms);
    TEST_ASSERT_EQUAL_STRING("ask", b->press[MF_PRESS_DOUBLE - 1].action);
    TEST_ASSERT_EQUAL_UINT8(MF_CUE_ASK_START, b->press[MF_PRESS_DOUBLE - 1].cue);
    TEST_ASSERT_TRUE(b->press[MF_PRESS_DOUBLE - 1].listen_after_reply);
    TEST_ASSERT_EQUAL_UINT16(1500, b->press[MF_PRESS_DOUBLE - 1].silence_end_ms);
    TEST_ASSERT_TRUE(mf_button_is_off(&b->press[MF_PRESS_TRIPLE - 1]));
    TEST_ASSERT_TRUE(mf_button_is_off(&b->press[MF_PRESS_HOLD - 1]));
    TEST_ASSERT_EQUAL_UINT16(MF_TAP_WINDOW_MS_DEFAULT, b->tap_window_ms);
}

static void test_a_policy_without_the_block_is_the_old_fixture_both_ways_and_keeps_the_default_map(void)
{
    mf_policy_t p;
    const char *fx = fixture_text("policy_default.json");

    TEST_ASSERT_EQUAL_INT(0, mf_policy_parse(fx, (int)strlen(fx), &p));
    TEST_ASSERT_FALSE(p.buttons.present);
    TEST_ASSERT_EQUAL_STRING("ask", mf_buttons_of(&p)->press[MF_PRESS_DOUBLE - 1].action);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_policy_json(&p, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING(fx, OUT);
}

static void test_the_policy_with_the_default_map_is_the_fixture_both_ways(void)
{
    mf_policy_t p;
    const char *fx = fixture_text("voice_ask/policy_buttons_default.json");

    TEST_ASSERT_EQUAL_INT(0, mf_policy_parse(fx, (int)strlen(fx), &p));
    TEST_ASSERT_TRUE(p.buttons.present);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_policy_json(&p, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING(fx, OUT);
    mf_policy_default(&p, 1);
    mf_buttons_default(&p.buttons);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_policy_json(&p, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING(fx, OUT);                          /* the built in default map says what the fixture says */
}

static void test_a_custom_map_round_trips_and_an_action_that_is_off_carries_nothing_else(void)
{
    mf_policy_t p;
    const char *fx = fixture_text("voice_ask/policy_buttons_custom.json");

    TEST_ASSERT_EQUAL_INT(0, mf_policy_parse(fx, (int)strlen(fx), &p));
    TEST_ASSERT_EQUAL_UINT16(600, p.buttons.tap_window_ms);
    TEST_ASSERT_EQUAL_STRING("note", p.buttons.press[MF_PRESS_SINGLE - 1].action);
    TEST_ASSERT_EQUAL_UINT16(2500, p.buttons.press[MF_PRESS_DOUBLE - 1].silence_end_ms);
    TEST_ASSERT_EQUAL_STRING("memo", p.buttons.press[MF_PRESS_HOLD - 1].action);
    TEST_ASSERT_TRUE(mf_button_is_off(&p.buttons.press[MF_PRESS_TRIPLE - 1]));
    TEST_ASSERT_GREATER_THAN_INT(0, mf_policy_json(&p, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING(fx, OUT);
}

static void test_a_map_the_spec_does_not_allow_is_refused(void)
{
    static const char *const BAD[] = {
        "voice_ask/invalid/policy_buttons_bad_action.json",         "voice_ask/invalid/policy_buttons_missing_pattern.json",
        "voice_ask/invalid/policy_buttons_silence_too_short.json", "voice_ask/invalid/policy_buttons_window_out_of_range.json",
        "voice_ask/invalid/policy_buttons_bad_cue.json",
    };
    mf_policy_t p;

    for (unsigned i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        const char *t = fixture_text(BAD[i]);

        TEST_ASSERT_EQUAL_INT_MESSAGE(-EINVAL, mf_policy_parse(t, (int)strlen(t), &p), BAD[i]);
    }
}

static void test_the_set_policy_command_carries_the_map(void)
{
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("voice_ask/command_set_policy_buttons.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_SET_POLICY, C.kind);
    TEST_ASSERT_TRUE(C.policy.buttons.present);
    TEST_ASSERT_EQUAL_STRING("ask", C.policy.buttons.press[MF_PRESS_DOUBLE - 1].action);
}

/* ---------------------------------------------------------------- cue and listen commands */

static void test_the_cue_command_takes_the_four_cues_a_relay_may_ask_for(void)
{
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("voice_ask/command_cue_done.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_CUE, C.kind);
    TEST_ASSERT_EQUAL_UINT8(MF_CUE_DONE, C.cue);
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("voice_ask/command_cue_error.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CUE_ERROR, C.cue);
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("voice_ask/command_cue_processing.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CUE_PROCESSING, C.cue);
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("voice_ask/command_cue_conversation_over.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CUE_CONVERSATION_OVER, C.cue);
    TEST_ASSERT_EQUAL_INT(-EINVAL, parse_fixture("voice_ask/invalid/command_cue_start.json", &C));     /* a relay cannot play the device's own cues */
    TEST_ASSERT_EQUAL_STRING("cue", mf_cmd_name(MF_CMD_CUE));
}

static void test_the_listen_command_parses_with_and_without_its_optional_members(void)
{
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("voice_ask/command_listen.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_LISTEN, C.kind);
    TEST_ASSERT_EQUAL_STRING("t1", C.listen.thread_id);
    TEST_ASSERT_EQUAL_STRING("ask", C.listen.action);
    TEST_ASSERT_EQUAL_UINT8(8, C.listen.wait_s);
    TEST_ASSERT_EQUAL_UINT16(2, C.listen.turn);
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("voice_ask/command_listen_minimal.json", &C));
    TEST_ASSERT_EQUAL_STRING("ask", C.listen.action);                       /* the default action of a turn */
    TEST_ASSERT_EQUAL_UINT16(0, C.listen.turn);
    TEST_ASSERT_EQUAL_STRING("listen", mf_cmd_name(MF_CMD_LISTEN));
}

static void test_a_listen_the_spec_does_not_allow_is_refused(void)
{
    static const char *const BAD[] = {
        "voice_ask/invalid/command_listen_no_thread.json", "voice_ask/invalid/command_listen_wait_zero.json",
        "voice_ask/invalid/command_listen_wait_too_long.json", "voice_ask/invalid/command_listen_action_off.json",
    };

    for (unsigned i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(-EINVAL, parse_fixture(BAD[i], &C), BAD[i]);
    }
}

static void test_the_notes_are_the_fixtures_byte_for_byte(void)
{
    mf_listen_note_t n = {.state = MF_LISTEN_STARTED};

    strcpy(n.thread_id, "t1");
    same_text("voice_ask/notification_listen_started.json", mf_note_listen_json(&n, OUT, sizeof(OUT)));
    n.state = MF_LISTEN_REFUSED;
    n.reason = MF_LISTEN_R_BUSY;
    same_text("voice_ask/notification_listen_refused.json", mf_note_listen_json(&n, OUT, sizeof(OUT)));
    n.state = MF_LISTEN_TIMEOUT;
    n.reason = MF_LISTEN_R_NONE;
    same_text("voice_ask/notification_listen_timeout.json", mf_note_listen_json(&n, OUT, sizeof(OUT)));
    n.state = MF_LISTEN_STOPPED;
    n.reason = MF_LISTEN_R_BUTTON;
    same_text("voice_ask/notification_listen_stopped.json", mf_note_listen_json(&n, OUT, sizeof(OUT)));
    same_text("voice_ask/notification_cue_ack.json", mf_note_cue_json(MF_CUE_DONE, OUT, sizeof(OUT)));
}

/* ---------------------------------------------------------------- segments */

static mf_stamp_t at(uint64_t s)
{
    return (mf_stamp_t){.clock_ms = 1700000000000ull + s * 1000u, .mono_ms = s * 1000u};
}

static mf_seg_t memo_seg(uint32_t rec, uint32_t packets, uint32_t length_ms, uint8_t tail, uint64_t start_s)
{
    mf_seg_t g;

    memset(&g, 0, sizeof(g));
    g.rec = rec;
    g.lane = MF_LANE_MEMO;
    g.klass = MF_CLASS_INSTRUCTION;
    g.state = MF_SEG_NEW;
    g.packets = packets;
    g.length_ms = length_ms;
    g.sha256[31] = tail;
    g.start = at(start_s);
    g.flags = MF_SEGF_HAS_MEMO;
    g.pressed = at(start_s);
    g.released = (mf_stamp_t){.clock_ms = at(start_s).clock_ms + length_ms, .mono_ms = at(start_s).mono_ms + length_ms};
    return g;
}

static void test_the_segment_records_of_an_ask_a_listen_turn_and_a_single_press_memo_are_the_fixtures(void)
{
    mf_seg_t g = memo_seg(5, 150, 3000, 5, 7000);

    g.voice.press = MF_PRESS_DOUBLE;
    strcpy(g.voice.action, "ask");
    g.voice.nmarks = 1;
    g.voice.marks[0] = (mf_cue_mark_t){.at_ms = 240, .len_ms = mf_cue_total_ms(MF_CUE_ASK_START, true, true)};
    same_text("voice_ask/segment_ask.json", mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT)));

    g = memo_seg(6, 100, 2000, 6, 9000);
    strcpy(g.voice.action, "ask");
    strcpy(g.voice.thread_id, "t1");
    g.voice.turn = 2;
    same_text("voice_ask/segment_listen_turn.json", mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT)));

    g = memo_seg(7, 200, 4000, 7, 11000);
    g.voice.press = MF_PRESS_SINGLE;
    strcpy(g.voice.action, "memo");
    same_text("voice_ask/segment_memo_single.json", mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT)));
}

static void test_a_segment_with_no_voice_fields_is_the_old_fixture(void)
{
    mf_seg_t g = memo_seg(4, 475, 9500, 4, 3680);

    mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT));
    TEST_ASSERT_NULL(strstr(OUT, "\"press\""));
    TEST_ASSERT_NULL(strstr(OUT, "\"action\""));
    TEST_ASSERT_NULL(strstr(OUT, "cue_marks"));
    TEST_ASSERT_NULL(strstr(OUT, "thread_id"));
}

/* ---------------------------------------------------------------- the cue table */

static void test_the_cue_table_has_every_row_of_the_plan_and_the_names_match(void)
{
    /* the times of each form, in ms (docs/voice-ask-protocol.md) */
    static const struct {
        mf_cue_t k;
        unsigned nbuzz, ntone, nled;
        uint32_t buzz_total;
    } ROW[] = {
        {MF_CUE_MEMO_START, 1, 1, 1, 80},       {MF_CUE_ASK_START, 3, 3, 3, 410},         {MF_CUE_END_OF_TURN, 3, 3, 3, 240},
        {MF_CUE_NOTHING_HEARD, 1, 1, 1, 600},   {MF_CUE_PROCESSING, 0, 0, 6, 0},         {MF_CUE_DONE, 1, 1, 1, 80},
        {MF_CUE_ERROR, 5, 5, 5, 400},           {MF_CUE_NOT_SENT, 3, 1, 5, 750},          {MF_CUE_CONVERSATION_OVER, 3, 5, 1, 450},
    };

    for (unsigned i = 0; i < sizeof(ROW) / sizeof(ROW[0]); i++) {
        const mf_cue_def_t *d = mf_cue_def(ROW[i].k);
        uint32_t t = 0;
        mf_cue_t back;

        TEST_ASSERT_NOT_NULL(d);
        TEST_ASSERT_EQUAL_UINT(ROW[i].nbuzz, d->nbuzz);
        TEST_ASSERT_EQUAL_UINT(ROW[i].ntone, d->ntone);
        TEST_ASSERT_EQUAL_UINT(ROW[i].nled, d->nled);
        for (unsigned j = 0; j < d->nbuzz; j++) {
            t += d->buzz[j];
        }
        TEST_ASSERT_EQUAL_UINT32(ROW[i].buzz_total, t);
        TEST_ASSERT_TRUE(mf_cue_from_name(mf_cue_name(ROW[i].k), &back));
        TEST_ASSERT_EQUAL_INT(ROW[i].k, back);
    }
    TEST_ASSERT_NULL(mf_cue_def(MF_CUE_NONE));
    TEST_ASSERT_FALSE(mf_cue_relay_may_ask(MF_CUE_ASK_START));
    TEST_ASSERT_TRUE(mf_cue_relay_may_ask(MF_CUE_PROCESSING));
    /* the shared pulses stay what they were: the Memo start is today's short pulse, the End of turn today's double, the Nothing heard today's long */
    TEST_ASSERT_EQUAL_UINT16(80, mf_cue_def(MF_CUE_MEMO_START)->buzz[0]);
    TEST_ASSERT_EQUAL_UINT16(600, mf_cue_def(MF_CUE_NOTHING_HEARD)->buzz[0]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_default_map_is_press_memo_double_ask_and_the_rest_off);
    RUN_TEST(test_a_policy_without_the_block_is_the_old_fixture_both_ways_and_keeps_the_default_map);
    RUN_TEST(test_the_policy_with_the_default_map_is_the_fixture_both_ways);
    RUN_TEST(test_a_custom_map_round_trips_and_an_action_that_is_off_carries_nothing_else);
    RUN_TEST(test_a_map_the_spec_does_not_allow_is_refused);
    RUN_TEST(test_the_set_policy_command_carries_the_map);
    RUN_TEST(test_the_cue_command_takes_the_four_cues_a_relay_may_ask_for);
    RUN_TEST(test_the_listen_command_parses_with_and_without_its_optional_members);
    RUN_TEST(test_a_listen_the_spec_does_not_allow_is_refused);
    RUN_TEST(test_the_notes_are_the_fixtures_byte_for_byte);
    RUN_TEST(test_the_segment_records_of_an_ask_a_listen_turn_and_a_single_press_memo_are_the_fixtures);
    RUN_TEST(test_a_segment_with_no_voice_fields_is_the_old_fixture);
    RUN_TEST(test_the_cue_table_has_every_row_of_the_plan_and_the_names_match);
    return UNITY_END();
}
