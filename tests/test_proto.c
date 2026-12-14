/* the relay protocol on the device. Every message the device writes is the shared fixture, byte for byte; every message it
 * reads is checked against the same ranges as the server's schemas. The fixtures are owned by texzel-server. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "fixture.h"
#include "mf_json.h"
#include "mf_proto.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2, mf_cap_dk1, mf_cap_cv1, mf_cap_clip, mf_cap_xiao_esp32s3;

void setUp(void) {}
void tearDown(void) {}

static char OUT[8192];

static void same_text(const char *fixture, int len)
{
    TEST_ASSERT_GREATER_THAN_INT(0, len);
    TEST_ASSERT_EQUAL_STRING(fixture_text(fixture), OUT);
}

/* ---------------------------------------------------------------- the writer and reader */

static void test_the_writer_makes_canonical_text_and_refuses_unsorted_keys(void)
{
    mf_jw_t w;

    mf_jw_init(&w, OUT, sizeof(OUT));
    mf_jw_obj(&w);
    mf_jw_key(&w, "a");
    mf_jw_arr(&w);
    mf_jw_u64(&w, 1);
    mf_jw_i64(&w, -20);
    mf_jw_obj(&w);
    mf_jw_key(&w, "x");
    mf_jw_bool(&w, true);
    mf_jw_end_obj(&w);
    mf_jw_end_arr(&w);
    mf_jw_key(&w, "b");
    mf_jw_str(&w, "t");
    mf_jw_end_obj(&w);
    TEST_ASSERT_EQUAL_INT(32, mf_jw_done(&w));
    TEST_ASSERT_EQUAL_STRING("{\"a\":[1,-20,{\"x\":true}],\"b\":\"t\"}", OUT);

    mf_jw_init(&w, OUT, sizeof(OUT));
    mf_jw_obj(&w);
    mf_jw_key(&w, "b");
    mf_jw_u64(&w, 1);
    mf_jw_key(&w, "a");
    mf_jw_u64(&w, 2);
    mf_jw_end_obj(&w);
    TEST_ASSERT_EQUAL_INT(-1, mf_jw_done(&w));              /* keys out of order */
}

static void test_the_writer_reports_overflow(void)
{
    char small[8];
    mf_jw_t w;

    mf_jw_init(&w, small, sizeof(small));
    mf_jw_obj(&w);
    mf_jw_key(&w, "long_key_name");
    mf_jw_u64(&w, 1234567);
    mf_jw_end_obj(&w);
    TEST_ASSERT_EQUAL_INT(-1, mf_jw_done(&w));
}

static void test_the_reader_finds_keys_and_skips_what_it_does_not_know(void)
{
    static const char js[] = "{\"extra\":{\"deep\":[1,2,{\"x\":3}]},\"n\":-7,\"ok\":true,\"s\":\"hi\"}";
    mf_jtok_t tok[32];
    mf_jdoc_t d;
    int64_t v;
    bool b;
    char s[8];

    TEST_ASSERT_GREATER_THAN_INT(0, mf_json_parse(&d, js, sizeof(js) - 1, tok, 32));
    TEST_ASSERT_TRUE(mf_json_int(&d, mf_json_get(&d, 0, "n"), &v));
    TEST_ASSERT_EQUAL_INT64(-7, v);
    TEST_ASSERT_TRUE(mf_json_bool(&d, mf_json_get(&d, 0, "ok"), &b) && b);
    TEST_ASSERT_TRUE(mf_json_str(&d, mf_json_get(&d, 0, "s"), s, sizeof(s)));
    TEST_ASSERT_EQUAL_STRING("hi", s);
    TEST_ASSERT_EQUAL_INT(-1, mf_json_get(&d, 0, "missing"));
}

static void test_the_reader_refuses_floats_escapes_and_broken_text(void)
{
    mf_jtok_t tok[16];
    mf_jdoc_t d;

    TEST_ASSERT_LESS_THAN_INT(0, mf_json_parse(&d, "{\"a\":1.5}", 9, tok, 16));
    TEST_ASSERT_LESS_THAN_INT(0, mf_json_parse(&d, "{\"a\":1e3}", 9, tok, 16));
    TEST_ASSERT_LESS_THAN_INT(0, mf_json_parse(&d, "{\"a\":\"x\\n\"}", 11, tok, 16));
    TEST_ASSERT_LESS_THAN_INT(0, mf_json_parse(&d, "{\"a\":[1,2}", 10, tok, 16));
    TEST_ASSERT_LESS_THAN_INT(0, mf_json_parse(&d, "{\"a\":1", 6, tok, 16));
    TEST_ASSERT_LESS_THAN_INT(0, mf_json_parse(&d, "", 0, tok, 16));
}

/* ---------------------------------------------------------------- capability */

/* every capability record lists the microphone as a capture input, so the server can offer it. The server's fixtures do not have the field yet
 * (the Texzel server owns them): until they do, the fixture text with this member added in its sorted place is the expected text, and once they have it
 * the fixture is compared as it is. */
#define CAPTURE_CAP "\"capture\":{\"command\":true,\"inputs\":[{\"channels\":1,\"id\":\"mic\",\"kind\":\"mic\",\"rate\":16000}],\"max_s\":86400},"

static void cap_matches(const mf_capability_t *board, const char *device_id, const char *fixture)
{
    mf_capability_t c = *board;
    char want[8192];
    const char *fx = fixture_text(fixture), *at;

    strcpy(c.device_id, device_id);
    strcpy(c.fw_version, "0.1.0");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, OUT, sizeof(OUT)));
    if (strstr(fx, "\"capture\":")) {
        TEST_ASSERT_EQUAL_STRING(fx, OUT);
        return;
    }
    at = strstr(fx, "\"device_id\"");
    TEST_ASSERT_NOT_NULL(at);
    snprintf(want, sizeof(want), "%.*s%s%s", (int)(at - fx), fx, CAPTURE_CAP, at);
    TEST_ASSERT_EQUAL_STRING(want, OUT);
}

static void test_every_board_writes_its_capability_fixture(void)
{
    cap_matches(&mf_cap_dk2, "dk2-0001", "capability_dk2.json");
    cap_matches(&mf_cap_dk1, "dk1-0001", "capability_dk1.json");
    cap_matches(&mf_cap_cv1, "cv1-0001", "capability_cv1.json");
    cap_matches(&mf_cap_clip, "clip-0001", "capability_clip.json");
    cap_matches(&mf_cap_xiao_esp32s3, "esp-0001", "capability_xiao_esp32s3.json");
}

static void test_capability_adapts_without_a_model_check_anywhere_in_core(void)
{
    mf_capability_t c = mf_cap_cv1;

    strcpy(c.device_id, "x");
    strcpy(c.fw_version, "1");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, OUT, sizeof(OUT)));
    TEST_ASSERT_NOT_NULL(strstr(OUT, "\"hours\":34"));       /* 512 MB: the Devices page says "about 33 hours, soldered" */
    TEST_ASSERT_NOT_NULL(strstr(OUT, "\"kind\":\"sd_nand\""));
    TEST_ASSERT_NOT_NULL(strstr(OUT, "\"removable\":false"));
}

/* One mode, on the bootloader the board ships with: the record has no "protection" and no "bootloader" field any more. A server still reads old records that have them. */
static void test_the_capability_has_no_protection_and_no_bootloader_field(void)
{
    mf_capability_t c = mf_cap_cv1;

    strcpy(c.device_id, "x");
    strcpy(c.fw_version, "1");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, OUT, sizeof(OUT)));
    TEST_ASSERT_NULL(strstr(OUT, "\"bootloader\""));
    TEST_ASSERT_NULL(strstr(OUT, "\"protection\""));
}

/* ---------------------------------------------------------------- policy */

static void test_the_default_policy_is_the_fixture_both_ways(void)
{
    mf_policy_t p, q;
    const char *fx = fixture_text("policy_default.json");

    mf_policy_default(&p, 1);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_policy_json(&p, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING(fx, OUT);
    TEST_ASSERT_EQUAL_INT(0, mf_policy_parse(fx, (int)strlen(fx), &q));
    TEST_ASSERT_GREATER_THAN_INT(0, mf_policy_json(&q, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING(fx, OUT);                        /* what was read is what the built in defaults say */
}

static void test_a_policy_with_other_values_round_trips(void)
{
    mf_policy_t p, q;
    char again[8192];

    mf_policy_default(&p, 9);
    p.upload.mode = MF_UPLOAD_CHARGING;
    p.detector.mode = MF_DETECT_PUSH_TO_TALK;
    p.detector.threshold_db = 14;
    p.ptt.gesture = MF_MEMO_GESTURE_PTT;
    p.storage.on_full = MF_ON_FULL_OVERWRITE_CONFIRMED;
    p.adv.steps[0].interval_ms = 250;
    mf_policy_json(&p, OUT, sizeof(OUT));
    TEST_ASSERT_EQUAL_INT(0, mf_policy_parse(OUT, (int)strlen(OUT), &q));
    mf_policy_json(&q, again, sizeof(again));
    TEST_ASSERT_EQUAL_STRING(OUT, again);
    TEST_ASSERT_EQUAL_UINT8(MF_MEMO_GESTURE_PTT, q.ptt.gesture);
    TEST_ASSERT_EQUAL_UINT8(14, q.detector.threshold_db);
}

static void test_the_policy_the_server_refuses_the_device_refuses_too(void)
{
    mf_policy_t p;
    const char *bad_gesture = fixture_text("invalid/policy_bad_gesture.json");
    const char *future = fixture_text("invalid/policy_future_version.json");

    TEST_ASSERT_EQUAL_INT(-EINVAL, mf_policy_parse(bad_gesture, (int)strlen(bad_gesture), &p));
    TEST_ASSERT_EQUAL_INT(-EINVAL, mf_policy_parse(future, (int)strlen(future), &p));
    TEST_ASSERT_EQUAL_INT(-EINVAL, mf_policy_parse("{}", 2, &p));
}

static void test_policy_values_out_of_range_are_refused(void)
{
    mf_policy_t p;
    const char *fx = fixture_text("policy_default.json");
    char bad[8192];
    static const char *const from[] = {"\"threshold_db\":9", "\"hangover_s\":10", "\"preroll_s\":3", "\"full_pct\":95", "\"max_s\":60", "\"burst_minutes\":30"};
    static const char *const to[] = {"\"threshold_db\":99", "\"hangover_s\":0", "\"preroll_s\":9", "\"full_pct\":101", "\"max_s\":5", "\"burst_minutes\":0"};

    for (unsigned i = 0; i < sizeof(from) / sizeof(from[0]); i++) {
        const char *at = strstr(fx, from[i]);

        TEST_ASSERT_NOT_NULL(at);
        int head = (int)(at - fx);
        snprintf(bad, sizeof(bad), "%.*s%s%s", head, fx, to[i], at + strlen(from[i]));
        TEST_ASSERT_EQUAL_INT_MESSAGE(-EINVAL, mf_policy_parse(bad, (int)strlen(bad), &p), from[i]);
    }
}

/* ---------------------------------------------------------------- commands */

static int parse_fixture(const char *name, mf_cmd_t *c)
{
    const char *t = fixture_text(name);

    return mf_cmd_parse(t, (int)strlen(t), c);
}

static mf_cmd_t C;

static void test_every_command_fixture_is_understood(void)
{
    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_confirm.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_CONFIRM, C.kind);
    TEST_ASSERT_EQUAL_UINT8(1, C.nrefs);
    TEST_ASSERT_EQUAL_UINT32(1, C.refs[0].rec);
    TEST_ASSERT_EQUAL_UINT8(3, C.refs[0].nseq);
    TEST_ASSERT_EQUAL_UINT32(2, C.refs[0].seqs[2]);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_mark_sent.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_MARK_SENT, C.kind);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_ack_priority.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_ACK_PRIORITY, C.kind);
    TEST_ASSERT_EQUAL_UINT8(1, C.nrecs);
    TEST_ASSERT_EQUAL_UINT32(4, C.recs[0]);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_set_policy.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_SET_POLICY, C.kind);
    TEST_ASSERT_EQUAL_UINT32(1, C.policy.version);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_set_order.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_SET_ORDER, C.kind);
    TEST_ASSERT_EQUAL_UINT8(2, C.nrelays);
    TEST_ASSERT_EQUAL_STRING("tray-home", C.relays[0]);
    TEST_ASSERT_EQUAL_UINT32(3, C.order_version);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_handover.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_HANDOVER, C.kind);
    TEST_ASSERT_EQUAL_STRING("tray-home", C.relays[0]);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_release.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_RELEASE, C.kind);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_set_time.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_SET_TIME, C.kind);
    TEST_ASSERT_EQUAL_UINT64(1700000000000ull, C.wall_ms);

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_format_card.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_FORMAT_CARD, C.kind);
}

static void test_commands_the_server_refuses_the_device_refuses_too(void)
{
    TEST_ASSERT_LESS_THAN_INT(0, parse_fixture("invalid/command_unknown.json", &C));
    TEST_ASSERT_LESS_THAN_INT(0, parse_fixture("invalid/command_empty_confirm.json", &C));
    TEST_ASSERT_LESS_THAN_INT(0, mf_cmd_parse("{\"cmd\":\"format_card\",\"confirmed\":false}", 38, &C));
    TEST_ASSERT_LESS_THAN_INT(0, mf_cmd_parse("{\"cmd\":\"format_card\"}", 21, &C));           /* never without the owner's confirmation */
    TEST_ASSERT_LESS_THAN_INT(0, mf_cmd_parse("{\"cmd\":\"confirm\",\"segments\":[{\"recording_id\":\"x9\",\"seqs\":[1]}]}", 62, &C));
    TEST_ASSERT_LESS_THAN_INT(0, mf_cmd_parse("[1]", 3, &C));
}

/* power_off is an addition the server's schemas and fixtures do not have yet (the Texzel server owns them). The texts here are
 * the ones to add there: command {"cmd":"power_off","confirmed":true}, acknowledgement {"cmd":"power_off","note":"ack"}. */
static void test_power_off_command_and_acknowledgement(void)
{
    static const char ok[] = "{\"cmd\":\"power_off\",\"confirmed\":true}";
    static const char unconfirmed[] = "{\"cmd\":\"power_off\",\"confirmed\":false}";
    static const char bare[] = "{\"cmd\":\"power_off\"}";
    char out[64];
    int n;

    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(ok, (int)strlen(ok), &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_POWER_OFF, C.kind);
    TEST_ASSERT_LESS_THAN_INT(0, mf_cmd_parse(unconfirmed, (int)strlen(unconfirmed), &C));
    TEST_ASSERT_LESS_THAN_INT(0, mf_cmd_parse(bare, (int)strlen(bare), &C));          /* never without the owner's confirmation */
    n = mf_note_power_off_ack_json(out, sizeof(out));
    TEST_ASSERT_EQUAL_INT((int)strlen("{\"cmd\":\"power_off\",\"note\":\"ack\"}"), n);
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"power_off\",\"note\":\"ack\"}", out);
    TEST_ASSERT_EQUAL_INT(-1, mf_note_power_off_ack_json(out, 8));
}

/* the capture command, its answers and the capability member are additions the server's schemas and fixtures do not have yet (the Texzel server
 * owns them). The texts here are the ones to add there; docs/protocol-capture.md lists them with the rules. */
static void test_capture_command_is_read_and_its_limits_are_the_schemas(void)
{
    static const char start[] = "{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}";
    static const char stop[] = "{\"cmd\":\"capture\",\"on\":false}";
    static const char *const bad[] = {
        "{\"cmd\":\"capture\"}",                                                                         /* no on */
        "{\"cmd\":\"capture\",\"on\":\"yes\"}",                                                          /* not a boolean */
        "{\"cmd\":\"capture\",\"on\":true,\"max_s\":60}",                                                /* no recording */
        "{\"cmd\":\"capture\",\"on\":true,\"recording_id\":\"r9\"}",                                     /* no length */
        "{\"cmd\":\"capture\",\"on\":true,\"recording_id\":\"r9\",\"max_s\":0}",                         /* a capture of no length */
        "{\"cmd\":\"capture\",\"on\":true,\"recording_id\":\"r9\",\"max_s\":86401}",                     /* above 1440 minutes */
        "{\"cmd\":\"capture\",\"on\":true,\"recording_id\":\"x9\",\"max_s\":60}",                        /* not a recording id */
        "{\"cmd\":\"capture\",\"on\":true,\"recording_id\":\"r0\",\"max_s\":60}",                        /* r0 is nothing */
    };

    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(start, (int)strlen(start), &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_CAPTURE, C.kind);
    TEST_ASSERT_TRUE(C.capture.on);
    TEST_ASSERT_EQUAL_UINT32(9, C.capture.rec);
    TEST_ASSERT_EQUAL_UINT32(3600, C.capture.max_s);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(stop, (int)strlen(stop), &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_CAPTURE, C.kind);
    TEST_ASSERT_FALSE(C.capture.on);
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_LESS_THAN_INT_MESSAGE(0, mf_cmd_parse(bad[i], (int)strlen(bad[i]), &C), bad[i]);
    }
    static const char top[] = "{\"cmd\":\"capture\",\"max_s\":86400,\"on\":true,\"recording_id\":\"r4000000000\"}";

    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(top, (int)strlen(top), &C));                    /* the largest the schema allows */
    TEST_ASSERT_EQUAL_UINT32(86400, C.capture.max_s);
}

static void test_capture_notes_are_canonical_text(void)
{
    mf_capture_note_t n = {.state = MF_CAPTURE_STARTED, .by_command = true, .rec = 9, .max_s = 3600};

    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_capture_json(&n, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"max_s\":3600,\"note\":\"capture\",\"recording_id\":\"r9\",\"state\":\"started\"}", OUT);

    n = (mf_capture_note_t){.state = MF_CAPTURE_STOPPED, .reason = MF_CAPTURE_R_MAX_LENGTH, .rec = 9, .elapsed_s = 3600};
    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_capture_json(&n, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"device\",\"elapsed_s\":3600,\"note\":\"capture\",\"reason\":\"max_length\",\"recording_id\":\"r9\",\"state\":\"stopped\"}", OUT);

    n = (mf_capture_note_t){.state = MF_CAPTURE_REFUSED, .reason = MF_CAPTURE_R_LOW_BATTERY, .by_command = true, .rec = 9};
    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_capture_json(&n, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"low_battery\",\"recording_id\":\"r9\",\"state\":\"refused\"}", OUT);

    n = (mf_capture_note_t){.state = MF_CAPTURE_STOPPED, .reason = MF_CAPTURE_R_OWNER, .by_command = true};       /* a stop when none ran has no recording */
    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_capture_json(&n, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_STRING("{\"by\":\"command\",\"elapsed_s\":0,\"note\":\"capture\",\"reason\":\"owner\",\"state\":\"stopped\"}", OUT);

    TEST_ASSERT_EQUAL_INT(-1, mf_note_capture_json(&n, OUT, 20));
    n.reason = 99;
    TEST_ASSERT_EQUAL_INT(-1, mf_note_capture_json(&n, OUT, sizeof(OUT)));
}

static void test_the_capability_lists_the_microphone_as_a_capture_input_on_every_board(void)
{
    const mf_capability_t *boards[] = {&mf_cap_dk2, &mf_cap_dk1, &mf_cap_cv1, &mf_cap_clip, &mf_cap_xiao_esp32s3};

    for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(boards[i], OUT, sizeof(OUT)));
        TEST_ASSERT_NOT_NULL(strstr(OUT, "\"capture\":{\"command\":true,\"inputs\":[{\"channels\":1,\"id\":\"mic\",\"kind\":\"mic\",\"rate\":16000}],\"max_s\":86400}"));
    }
}

/* ---------------------------------------------------------------- status, segments, notifications */

static mf_stamp_t at(uint64_t s)
{
    return (mf_stamp_t){.clock_ms = 1700000000000ull + s * 1000, .mono_ms = s * 1000};
}

static void test_status_fixtures(void)
{
    mf_status_t s;

    memset(&s, 0, sizeof(s));
    s.at = at(3600);
    s.battery_pct = 82;
    s.storage = (mf_store_stats_t){.used_bytes = 4200000, .total_bytes = 32000000000ull, .unconfirmed = 0, .lost = 0, .state = MF_STORE_OK, .worst_io_stall_ms = 180};
    s.adv_phase = MF_ADV_SLOW;
    s.policy_version = 1;
    same_text("status_idle.json", mf_status_json("dk2-0001", &s, OUT, sizeof(OUT)));

    memset(&s, 0, sizeof(s));
    s.at = at(3700);
    s.battery_pct = 81;
    s.storage = (mf_store_stats_t){.used_bytes = 4200000, .total_bytes = 32000000000ull, .unconfirmed = 5, .state = MF_STORE_OK, .worst_io_stall_ms = 180};
    s.pending_instruction = 1;
    s.pending_context = 2;
    s.has_oldest = true;
    s.oldest_instruction_at = at(3690);
    s.adv_phase = MF_ADV_PRIORITY;
    s.recording = true;
    s.policy_version = 1;
    same_text("status_memo_pending.json", mf_status_json("dk2-0001", &s, OUT, sizeof(OUT)));
}

static mf_seg_t seg(uint32_t rec, uint32_t seq, uint8_t klass, uint8_t state, uint32_t packets, uint32_t length_ms, uint8_t hash_tail, mf_stamp_t start)
{
    mf_seg_t g;

    memset(&g, 0, sizeof(g));
    g.rec = rec;
    g.seq = seq;
    g.klass = klass;
    g.state = state;
    g.packets = packets;
    g.length_ms = length_ms;
    g.sha256[31] = hash_tail;
    g.start = start;
    return g;
}

static void test_segment_fixtures_carry_class_stamps_context_span_and_anchor(void)
{
    mf_seg_t g = seg(1, 0, MF_CLASS_NORMAL, MF_SEG_NEW, 30000, 600000, 1, at(100));

    g.flags = MF_SEGF_HAS_ANCHOR;
    g.wall_start_ms = 1700000100000ull;
    same_text("segment_ambient.json", mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT)));

    g = seg(1, 3, MF_CLASS_NORMAL, MF_SEG_NEW, 30000, 600000, 2, at(100));
    g.flags = MF_SEGF_HAS_SPAN;
    g.span_start_ms = 120000;
    g.span_end_ms = 135000;
    same_text("segment_ambient_ptt_span.json", mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT)));

    g = seg(1, 2, MF_CLASS_CONTEXT, MF_SEG_SENT, 30000, 600000, 3, at(100));
    g.context_for = 4;
    same_text("segment_context.json", mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT)));

    g = seg(4, 0, MF_CLASS_INSTRUCTION, MF_SEG_NEW, 475, 9500, 4, at(3680));
    g.flags = MF_SEGF_HAS_MEMO;
    g.pressed = at(3680);
    g.released = (mf_stamp_t){.clock_ms = 1700003689500ull, .mono_ms = 3689500};
    same_text("segment_memo.json", mf_segment_json("dk2-0001", &g, OUT, sizeof(OUT)));
}

static int parse_text(const char *json)
{
    return mf_cmd_parse(json, (int)strlen(json), &C);
}

static void test_the_offer_command_and_notes_are_the_fixtures(void)
{
    mf_seg_t page[2];

    TEST_ASSERT_EQUAL_INT(0, parse_fixture("command_offer.json", &C));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_OFFER, C.kind);
    TEST_ASSERT_EQUAL_UINT8(0, C.offer.reason);                    /* connect */
    TEST_ASSERT_EQUAL_UINT32(0, C.offer.start);
    TEST_ASSERT_EQUAL_UINT16(21, C.offer.tag);
    TEST_ASSERT_EQUAL_INT(0, parse_text("{\"cmd\":\"offer\",\"reason\":\"live\",\"start\":255,\"tag\":65535}"));
    TEST_ASSERT_EQUAL_UINT8(2, C.offer.reason);
    TEST_ASSERT_EQUAL_INT(0, parse_text("{\"cmd\":\"offer\",\"reason\":\"manual\",\"start\":4,\"tag\":0}"));
    TEST_ASSERT_EQUAL_UINT8(3, C.offer.reason);

    page[0] = seg(4, 0, MF_CLASS_INSTRUCTION, MF_SEG_NEW, 475, 9500, 4, at(3680));
    page[0].flags = MF_SEGF_HAS_MEMO;
    page[0].pressed = at(3680);
    page[0].released = (mf_stamp_t){.clock_ms = 1700003689500ull, .mono_ms = 3689500};
    page[0].length_bytes = 39900;
    page[1] = seg(1, 2, MF_CLASS_CONTEXT, MF_SEG_NEW, 30000, 600000, 3, at(100));
    page[1].context_for = 4;
    page[1].flags = MF_SEGF_HAS_ANCHOR;
    page[1].wall_start_ms = 1700000100000ull;
    page[1].length_bytes = 2520000;
    same_text("notification_offer.json", mf_note_offer_json(21, 0, 3, page, 2, OUT, sizeof(OUT)));

    page[0] = seg(1, 3, MF_CLASS_NORMAL, MF_SEG_NEW, 30000, 600000, 2, at(700));
    page[0].flags = MF_SEGF_HAS_SPAN;
    page[0].span_start_ms = 120000;
    page[0].span_end_ms = 135000;
    page[0].length_bytes = 2520000;
    same_text("notification_offer_page2.json", mf_note_offer_json(21, 2, 3, page, 1, OUT, sizeof(OUT)));
    same_text("notification_offer_empty.json", mf_note_offer_json(22, 0, 0, page, 0, OUT, sizeof(OUT)));
    TEST_ASSERT_EQUAL_INT(-1, mf_note_offer_json(1, 0, 3, page, 3, OUT, sizeof(OUT)));      /* a page holds at most two */
}

static void test_offers_the_server_refuses_the_device_refuses_too(void)
{
    TEST_ASSERT_LESS_THAN_INT(0, parse_fixture("invalid/command_offer_bad_reason.json", &C));
    TEST_ASSERT_LESS_THAN_INT(0, parse_fixture("invalid/command_offer_no_tag.json", &C));
    TEST_ASSERT_LESS_THAN_INT(0, parse_text("{\"cmd\":\"offer\",\"reason\":\"connect\",\"start\":256,\"tag\":1}"));
    TEST_ASSERT_LESS_THAN_INT(0, parse_text("{\"cmd\":\"offer\",\"reason\":\"connect\",\"start\":0,\"tag\":65536}"));
}

static void test_notification_fixtures(void)
{
    uint32_t seg0 = 0, lost[2] = {7, 8};
    mf_note_t n = {.kind = MF_NOTE_WARN, .used_pct = 80};

    same_text("notification_priority_ready.json", mf_note_priority_ready_json(4, &seg0, 1, OUT, sizeof(OUT)));
    same_text("notification_storage_warn.json", mf_note_json(&n, 0, OUT, sizeof(OUT)));
    n = (mf_note_t){.kind = MF_NOTE_NO_STORAGE};
    same_text("notification_storage_no_storage.json", mf_note_json(&n, 0, OUT, sizeof(OUT)));
    same_text("notification_lost.json", mf_note_lost_json(1, lost, 2, OUT, sizeof(OUT)));
    n = (mf_note_t){.kind = MF_NOTE_GAP, .from_mono_ms = 5000000, .to_mono_ms = 5400000};
    same_text("notification_gap.json", mf_note_json(&n, 1700000000000ll, OUT, sizeof(OUT)));
    n = (mf_note_t){.kind = 99};
    TEST_ASSERT_EQUAL_INT(-1, mf_note_json(&n, 0, OUT, sizeof(OUT)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_writer_makes_canonical_text_and_refuses_unsorted_keys);
    RUN_TEST(test_the_writer_reports_overflow);
    RUN_TEST(test_the_reader_finds_keys_and_skips_what_it_does_not_know);
    RUN_TEST(test_the_reader_refuses_floats_escapes_and_broken_text);
    RUN_TEST(test_every_board_writes_its_capability_fixture);
    RUN_TEST(test_capability_adapts_without_a_model_check_anywhere_in_core);
    RUN_TEST(test_the_capability_has_no_protection_and_no_bootloader_field);
    RUN_TEST(test_the_default_policy_is_the_fixture_both_ways);
    RUN_TEST(test_a_policy_with_other_values_round_trips);
    RUN_TEST(test_the_policy_the_server_refuses_the_device_refuses_too);
    RUN_TEST(test_policy_values_out_of_range_are_refused);
    RUN_TEST(test_every_command_fixture_is_understood);
    RUN_TEST(test_commands_the_server_refuses_the_device_refuses_too);
    RUN_TEST(test_power_off_command_and_acknowledgement);
    RUN_TEST(test_capture_command_is_read_and_its_limits_are_the_schemas);
    RUN_TEST(test_capture_notes_are_canonical_text);
    RUN_TEST(test_the_capability_lists_the_microphone_as_a_capture_input_on_every_board);
    RUN_TEST(test_status_fixtures);
    RUN_TEST(test_segment_fixtures_carry_class_stamps_context_span_and_anchor);
    RUN_TEST(test_notification_fixtures);
    RUN_TEST(test_the_offer_command_and_notes_are_the_fixtures);
    RUN_TEST(test_offers_the_server_refuses_the_device_refuses_too);
    return UNITY_END();
}
