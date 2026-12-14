/* advertising, upload policy, send order and commands, on a fake clock and a simulated card.
 * A changed rule reaches a wearable at its next relay connection and applies to the next recording, and the priority
 * advertising schedule after a memo (simulator half). The fixtures are shared with texzel-server. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fixture.h"
#include "mf_dev.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

static simcard_t card;
static mf_store_t st;
static mf_dev_t dev;
static mf_store_cfg_t cfg = {.memo_bytes = 64 * 1024, .slot_bytes = 16 * 1024};

#define PKT 80u

static mf_stamp_t at(uint64_t ms)
{
    return (mf_stamp_t){.clock_ms = 1700000000000ull + ms, .mono_ms = ms};
}

static void up(void)
{
    mf_capability_t cap = mf_cap_dk2;

    sim_init(&card, 40000);
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&st));
    strcpy(cap.device_id, "dk2-0001");
    strcpy(cap.fw_version, "0.1.0");
    mf_dev_init(&dev, &st, &cap, 0);
}

void setUp(void) {}
void tearDown(void)
{
    sim_free(&card);
}

static mf_seg_t put_seg(uint8_t lane, uint32_t rec, uint32_t seq, mf_class_t klass, uint64_t start_ms, const mf_close_t *info)
{
    mf_seg_t g = {.rec = rec, .seq = seq, .klass = (uint8_t)klass, .start = at(start_ms)}, out;
    uint8_t b[PKT];

    memset(b, (int)(rec + seq), sizeof(b));
    TEST_ASSERT_EQUAL_INT(0, mf_store_begin(&st, lane, &g));
    for (int i = 0; i < 20; i++) {
        TEST_ASSERT_EQUAL_INT(0, mf_store_append(&st, lane, b, PKT));
    }
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&st, lane, info, &out));
    return out;
}

static mf_seg_t make_memo(uint32_t rec, uint64_t pressed_ms, uint64_t released_ms)
{
    mf_close_t info = {.has_memo = true, .pressed = at(pressed_ms), .released = at(released_ms)};
    mf_seg_t m = put_seg(MF_LANE_MEMO, rec, 0, MF_CLASS_INSTRUCTION, pressed_ms, &info);

    mf_dev_memo_closed(&dev, &m, released_ms);
    return m;
}

static void apply_json(const char *json, uint64_t now)
{
    mf_cmd_t c;

    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(json, (int)strlen(json), &c));
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &c, now));
}

static void apply_segcmd(const char *cmd, uint32_t rec, uint32_t seq, uint64_t now)
{
    char js[160];

    snprintf(js, sizeof(js), "{\"cmd\":\"%s\",\"segments\":[{\"recording_id\":\"r%u\",\"seqs\":[%u]}]}", cmd, (unsigned)rec, (unsigned)seq);
    apply_json(js, now);
}

/* ---------------------------------------------------------------- the shared tables */

static char *next_line(char **cur)
{
    char *l = *cur;

    if (!l || !*l) {
        return NULL;
    }
    char *nl = strchr(l, '\n');

    if (nl) {
        *nl = 0;
        *cur = nl + 1;
    } else {
        *cur = NULL;
    }
    return l;
}

static void test_the_advertising_schedule_matches_the_shared_table(void)
{
    mf_policy_t p;
    char *text = strdup(fixture_text("schedule_default.tsv")), *cur = text, *l;
    int rows = 0;

    mf_policy_default(&p, 1);
    while ((l = next_line(&cur))) {
        char reset[16], press[16], phase[16];
        long t, interval;

        if (l[0] == '#' || !l[0]) {
            continue;
        }
        TEST_ASSERT_EQUAL_INT(5, sscanf(l, "%ld %15s %15s %15s %ld", &t, reset, press, phase, &interval));
        mf_adv_t a = mf_adv_at(&p, t, reset[0] == '-' ? -1 : atol(reset), press[0] == '-' ? -1 : atol(press));

        TEST_ASSERT_EQUAL_STRING_MESSAGE(phase, mf_adv_phase_name(a.phase), l);
        TEST_ASSERT_EQUAL_INT_MESSAGE(interval, a.interval_ms, l);
        rows++;
    }
    TEST_ASSERT_GREATER_THAN_INT(30, rows);
    free(text);
}

static mf_seg_t row_seg(const char *klass, long start_s, const char *state, int idx)
{
    mf_seg_t g;

    memset(&g, 0, sizeof(g));
    g.rec = (uint32_t)idx;
    g.klass = !strcmp(klass, "instruction") ? MF_CLASS_INSTRUCTION : !strcmp(klass, "context") ? MF_CLASS_CONTEXT : MF_CLASS_NORMAL;
    g.state = !strcmp(state, "new") ? MF_SEG_NEW : !strcmp(state, "sent") ? MF_SEG_SENT : MF_SEG_CONFIRMED;
    g.start.mono_ms = (uint64_t)start_s * 1000;
    return g;
}

static void test_the_send_order_matches_the_shared_table(void)
{
    char *text = strdup(fixture_text("send_order.tsv")), *cur = text, *l;
    mf_seg_t segs[16];
    int n = 0, checks = 0;
    mf_policy_t p;

    mf_policy_default(&p, 1);
    while ((l = next_line(&cur))) {
        if (l[0] == '#' || !l[0]) {
            continue;
        }
        if (!strncmp(l, "expect ", 7)) {
            char mode[16], reason[16], names[128];
            int charging;
            int order[16];

            TEST_ASSERT_EQUAL_INT(4, sscanf(l, "expect %15s %15s charging=%d: %127[^\n]", mode, reason, &charging, names));
            p.upload.mode = !strcmp(mode, "charging") ? MF_UPLOAD_CHARGING : !strcmp(mode, "manual") ? MF_UPLOAD_MANUAL : MF_UPLOAD_IMMEDIATE;
            int cnt = mf_send_order(segs, n, &p, !strcmp(reason, "manual") ? MF_PULL_MANUAL : MF_PULL_CONNECT, charging != 0, true, order);
            char got[128] = "";

            for (int i = 0; i < cnt; i++) {
                char one[8];

                snprintf(one, sizeof(one), "%ss%u", i ? " " : "", (unsigned)segs[order[i]].rec);
                strcat(got, one);
            }
            TEST_ASSERT_EQUAL_STRING_MESSAGE(names, got, l);
            checks++;
        } else {
            char name[8], klass[16], state[16];
            long start;

            TEST_ASSERT_EQUAL_INT(4, sscanf(l, "%7s %15s %ld %15s", name, klass, &start, state));
            segs[n] = row_seg(klass, start, state, atoi(name + 1));
            n++;
        }
    }
    TEST_ASSERT_EQUAL_INT(5, checks);
    free(text);
}

/* ---------------------------------------------------------------- advertising on a clock */

static void test_advertising_backs_off_then_resets_on_speech_and_the_charger(void)
{
    up();
    TEST_ASSERT_EQUAL_UINT16(100, mf_dev_adv(&dev, 1000).interval_ms);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_QUICK, mf_dev_adv(&dev, 31000).phase);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_NORMAL, mf_dev_adv(&dev, 121000).phase);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_SLOW, mf_dev_adv(&dev, 601000).phase);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_SLEEP, mf_dev_adv(&dev, 3600000).phase);
    mf_dev_reset_event(&dev, 3600000);                       /* speech starts */
    TEST_ASSERT_EQUAL_UINT16(100, mf_dev_adv(&dev, 3610000).interval_ms);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_SLEEP, mf_dev_adv(&dev, 3631000).phase);
    mf_dev_set_charging(&dev, true, 7200000);                /* the charger */
    TEST_ASSERT_EQUAL_UINT16(100, mf_dev_adv(&dev, 7201000).interval_ms);
}

static void test_a_sleep_cycle_is_five_seconds_on_and_fifty_five_off(void)
{
    int on = 0, off = 0;

    up();
    for (uint64_t s = 1800; s < 1800 + 120; s++) {
        mf_adv_t a = mf_dev_adv(&dev, s * 1000);

        TEST_ASSERT_EQUAL_UINT8(MF_ADV_SLEEP, a.phase);
        a.interval_ms ? on++ : off++;
    }
    TEST_ASSERT_EQUAL_INT(10, on);
    TEST_ASSERT_EQUAL_INT(110, off);
}

static void test_a_connected_device_does_not_advertise_and_a_gone_relay_restarts_the_clock(void)
{
    char cap[1024], status[2048];

    up();
    TEST_ASSERT_EQUAL_INT(0, mf_dev_connect(&dev, "phone-1", 5000000, cap, sizeof(cap), status, sizeof(status)));
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_HELD, mf_dev_adv(&dev, 5010000).phase);
    mf_dev_disconnect(&dev, 5020000);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_FAST, mf_dev_adv(&dev, 5030000).phase);        /* 10 s since the relay, not since boot */
}

/* ---------------------------------------------------------------- priority advertising */

static void test_after_a_memo_the_priority_schedule_runs_until_a_relay_acknowledges_it(void)
{
    uint64_t t0 = 3600000;                                   /* an hour alone: a sleep cycle */

    up();
    mf_seg_t m = make_memo(4, t0 - 9000, t0);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_PRIORITY, mf_dev_adv(&dev, t0 + 1000).phase);
    TEST_ASSERT_EQUAL_UINT16(100, mf_dev_adv(&dev, t0 + 1000).interval_ms);
    TEST_ASSERT_EQUAL_UINT16(250, mf_dev_adv(&dev, t0 + 125000).interval_ms);
    TEST_ASSERT_EQUAL_UINT16(1000, mf_dev_adv(&dev, t0 + 700000).interval_ms);
    for (uint64_t s = 700; s < 820; s++) {                   /* never a radio off gap while a memo waits */
        TEST_ASSERT_GREATER_THAN_UINT16(0, mf_dev_adv(&dev, t0 + s * 1000).interval_ms);
    }
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_SLEEP, mf_dev_adv(&dev, t0 + 2 * 3600000 + 1000).phase);      /* after 2 h the normal schedule resumes */
    /* a relay takes it: the schedule ends as soon as it acknowledges, not when it merely connects */
    mf_dev_connect(&dev, "phone-1", t0 + 60000, (char[1024]){0}, 1024, (char[2048]){0}, 2048);
    mf_dev_disconnect(&dev, t0 + 61000);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_PRIORITY, mf_dev_adv(&dev, t0 + 62000).phase);
    apply_segcmd("mark_sent", m.rec, m.seq, t0 + 62000);
    apply_json("{\"cmd\":\"ack_priority\",\"recording_ids\":[\"r4\"]}", t0 + 62000);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_FAST, mf_dev_adv(&dev, t0 + 63000).phase);                     /* 2 s since the relay */
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_QUICK, mf_dev_adv(&dev, t0 + 61000 + 40000).phase);
}

static void test_acknowledging_one_of_two_memos_keeps_the_schedule_running(void)
{
    up();
    mf_seg_t a = make_memo(4, 10000, 20000);
    make_memo(5, 400000, 410000);
    (void)a;
    apply_segcmd("mark_sent", 4, 0, 500000);
    apply_json("{\"cmd\":\"ack_priority\",\"recording_ids\":[\"r4\"]}", 500000);
    TEST_ASSERT_TRUE(dev.memo_pending);
    TEST_ASSERT_EQUAL_UINT64(410000, dev.press_ms);          /* restarts from the memo still waiting */
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_PRIORITY, mf_dev_adv(&dev, 500000).phase);
    apply_segcmd("mark_sent", 5, 0, 510000);
    apply_json("{\"cmd\":\"ack_priority\",\"recording_ids\":[\"r5\"]}", 510000);
    TEST_ASSERT_FALSE(dev.memo_pending);
}

static void test_the_status_read_carries_the_pending_memo_but_the_advertisement_has_no_flag(void)
{
    char cap[1024], status[2048];

    up();
    make_memo(4, 100000, 110000);
    put_seg(MF_LANE_AMBIENT, 1, 0, MF_CLASS_NORMAL, 0, NULL);
    mf_store_set_class(&st, 1, 0, MF_CLASS_CONTEXT, 4);
    TEST_ASSERT_EQUAL_INT(0, mf_dev_connect(&dev, "phone-1", 120000, cap, sizeof(cap), status, sizeof(status)));
    TEST_ASSERT_NOT_NULL(strstr(status, "\"instruction\":1"));
    TEST_ASSERT_NOT_NULL(strstr(status, "\"context\":1"));
    TEST_ASSERT_NOT_NULL(strstr(status, "\"oldest_instruction_at\":{\"clock_ms\":1700000110000,\"mono_ms\":110000}"));
    TEST_ASSERT_NOT_NULL(strstr(cap, "\"priority_classes\":3"));
}

static void test_priority_ready_is_sent_only_on_an_open_connection(void)
{
    char cap[1024], status[2048], note[256];

    up();
    make_memo(4, 1000, 5000);
    TEST_ASSERT_EQUAL_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));            /* nobody holds it */
    mf_dev_connect(&dev, "phone-1", 6000, cap, sizeof(cap), status, sizeof(status));
    make_memo(5, 7000, 9000);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));
    TEST_ASSERT_EQUAL_STRING("{\"note\":\"priority_ready\",\"recording_id\":\"r5\",\"segments\":[0]}", note);
    TEST_ASSERT_EQUAL_INT(0, mf_dev_take_note_json(&dev, note, sizeof(note)));
}

/* ---------------------------------------------------------------- upload policy and send order */

static void set_upload(uint8_t mode)
{
    dev.policy.upload.mode = mode;
}

static int offered(mf_pull_t reason, uint64_t now, mf_seg_t *out)
{
    return mf_dev_pull(&dev, reason, now, out, 64);
}

static void backlog_and_memo(void)
{
    up();
    put_seg(MF_LANE_AMBIENT, 1, 0, MF_CLASS_NORMAL, 0, NULL);
    put_seg(MF_LANE_AMBIENT, 1, 1, MF_CLASS_NORMAL, 60000, NULL);
    put_seg(MF_LANE_AMBIENT, 1, 2, MF_CLASS_NORMAL, 120000, NULL);
    mf_store_set_class(&st, 1, 1, MF_CLASS_CONTEXT, 4);
    mf_store_set_class(&st, 1, 2, MF_CLASS_CONTEXT, 4);
    make_memo(4, 180000, 190000);
    put_seg(MF_LANE_AMBIENT, 1, 3, MF_CLASS_NORMAL, 200000, NULL);
}

static void test_a_memo_and_its_context_ignore_every_upload_policy_and_come_first(void)
{
    mf_seg_t out[64];

    for (uint8_t mode = 0; mode < 4; mode++) {
        backlog_and_memo();
        set_upload(mode);
        int n = offered(MF_PULL_CONNECT, 300000, out);

        TEST_ASSERT_GREATER_OR_EQUAL_INT(3, n);
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_CLASS_INSTRUCTION, out[0].klass, "memo first");
        TEST_ASSERT_EQUAL_UINT8(MF_CLASS_CONTEXT, out[1].klass);
        TEST_ASSERT_EQUAL_UINT32(2, out[1].seq);               /* context newest first */
        TEST_ASSERT_EQUAL_UINT32(1, out[2].seq);
        if (mode == MF_UPLOAD_CHARGING || mode == MF_UPLOAD_MANUAL) {
            TEST_ASSERT_EQUAL_INT(3, n);                       /* the backlog waits */
        }
        sim_free(&card);
    }
}

static void test_the_backlog_goes_oldest_first_under_the_immediate_policy(void)
{
    mf_seg_t out[64];

    backlog_and_memo();
    set_upload(MF_UPLOAD_IMMEDIATE);
    int n = offered(MF_PULL_CONNECT, 300000, out);

    TEST_ASSERT_EQUAL_INT(5, n);
    TEST_ASSERT_EQUAL_UINT32(0, out[3].seq);                   /* normal, oldest first */
    TEST_ASSERT_EQUAL_UINT32(3, out[4].seq);
}

static void test_only_while_charging_and_manual_policies(void)
{
    mf_seg_t out[64];

    backlog_and_memo();
    set_upload(MF_UPLOAD_CHARGING);
    TEST_ASSERT_EQUAL_INT(3, offered(MF_PULL_CONNECT, 300000, out));
    mf_dev_set_charging(&dev, true, 310000);
    TEST_ASSERT_EQUAL_INT(5, offered(MF_PULL_CONNECT, 320000, out));
    set_upload(MF_UPLOAD_MANUAL);
    TEST_ASSERT_EQUAL_INT(5, offered(MF_PULL_MANUAL, 330000, out));       /* the owner tapped Sync */
    TEST_ASSERT_EQUAL_INT(3, offered(MF_PULL_BURST, 340000, out));
}

static void test_bursts_send_the_backlog_only_when_due(void)
{
    mf_seg_t out[64];

    backlog_and_memo();                                        /* the default policy: bursts every 30 minutes */
    TEST_ASSERT_EQUAL_INT(5, offered(MF_PULL_CONNECT, 300000, out));      /* first connection: a burst is due */
    TEST_ASSERT_EQUAL_INT(5, offered(MF_PULL_BURST, 400000, out));        /* the timer fires it */
    TEST_ASSERT_EQUAL_INT(3, offered(MF_PULL_CONNECT, 500000, out));      /* a reconnect a minute later does not */
    TEST_ASSERT_EQUAL_INT(5, offered(MF_PULL_CONNECT, 400000 + 31 * 60000, out));
}

/* ---------------------------------------------------------------- the offer request */

static void test_an_offer_pages_through_the_list_a_pull_would_give(void)
{
    mf_seg_t pulled[64], page[MF_OFFER_PAGE];
    uint32_t total;
    int got = 0;

    backlog_and_memo();
    set_upload(MF_UPLOAD_IMMEDIATE);
    int n = mf_dev_pull(&dev, MF_PULL_CONNECT, 300000, pulled, 64);
    TEST_ASSERT_EQUAL_INT(5, n);
    for (uint32_t start = 0;; start += MF_OFFER_PAGE) {
        int k = mf_dev_offer(&dev, MF_PULL_CONNECT, 9, start, 300001, page, &total);

        TEST_ASSERT_EQUAL_UINT32(5, total);
        for (int i = 0; i < k; i++, got++) {
            TEST_ASSERT_EQUAL_UINT32(pulled[got].rec, page[i].rec);
            TEST_ASSERT_EQUAL_UINT32(pulled[got].seq, page[i].seq);
            TEST_ASSERT_GREATER_THAN_UINT32(0, page[i].length_bytes);
        }
        if (start + MF_OFFER_PAGE >= total) {
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(5, got);
    TEST_ASSERT_EQUAL_INT(0, mf_dev_offer(&dev, MF_PULL_CONNECT, 9, 40, 300002, page, &total));      /* past the end: no entries, the total is still said */
    TEST_ASSERT_EQUAL_UINT32(5, total);
}

static void test_an_offer_follows_the_policy_and_only_its_first_page_counts_as_a_pull(void)
{
    mf_seg_t page[MF_OFFER_PAGE];
    uint32_t total;

    backlog_and_memo();                                                    /* bursts every 30 minutes */
    TEST_ASSERT_EQUAL_INT(2, mf_dev_offer(&dev, MF_PULL_CONNECT, 9, 0, 300000, page, &total));
    TEST_ASSERT_EQUAL_UINT32(5, total);                                    /* first connection: a burst is due */
    TEST_ASSERT_EQUAL_UINT64(300000, dev.last_pull_ms);
    mf_dev_offer(&dev, MF_PULL_CONNECT, 9, 2, 330000, page, &total);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(300000, dev.last_pull_ms, "a later page does not move the burst timer");
    TEST_ASSERT_EQUAL_UINT32(5, total);
    mf_dev_offer(&dev, MF_PULL_CONNECT, 9, 0, 360000, page, &total);
    TEST_ASSERT_EQUAL_UINT32(3, total);                                    /* a second first page a minute later: no backlog */
    mf_dev_offer(&dev, MF_PULL_LIVE, 9, 0, 370000, page, &total);
    TEST_ASSERT_EQUAL_UINT32(3, total);                                    /* live under bursts: the memo and its context only */
    set_upload(MF_UPLOAD_IMMEDIATE);
    mf_dev_offer(&dev, MF_PULL_LIVE, 9, 0, 380000, page, &total);
    TEST_ASSERT_EQUAL_UINT32(5, total);
    set_upload(MF_UPLOAD_MANUAL);
    mf_dev_offer(&dev, MF_PULL_BURST, 9, 0, 390000, page, &total);
    TEST_ASSERT_EQUAL_UINT32(3, total);
    mf_dev_offer(&dev, MF_PULL_MANUAL, 9, 0, 400000, page, &total);
    TEST_ASSERT_EQUAL_UINT32(5, total);
}

static void test_the_offer_command_is_answered_with_the_note_of_the_first_page(void)
{
    char js[] = "{\"cmd\":\"offer\",\"reason\":\"manual\",\"start\":0,\"tag\":77}", note[1024];
    mf_cmd_t c;

    backlog_and_memo();
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(js, (int)strlen(js), &c));
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &c, 300000));
    TEST_ASSERT_GREATER_THAN_INT(0, mf_dev_reply_json(&dev, &c, 0, note, sizeof(note)));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"note\":\"offer\""));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"tag\":77"));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"total\":5"));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"class\":\"instruction\""));
    TEST_ASSERT_NOT_NULL(strstr(note, "\"class\":\"context\""));
    TEST_ASSERT_NULL(strstr(note, "\"device_id\""));
    TEST_ASSERT_LESS_THAN_INT(1024, (int)strlen(note));
}

/* ---------------------------------------------------------------- the advertisement's manufacturer data */

static void test_the_manufacturer_data_is_the_shared_table(void)
{
    char *text = strdup(fixture_text("advert_layout.tsv")), *cur = text, *l;
    int rows = 0;

    while ((l = next_line(&cur))) {
        char holder[8], ad[32], rank[8];
        int memos, ctx, backlog, pressure;
        uint8_t out[MF_ADV_MFG_LEN];

        if (l[0] == '#' || !l[0]) {
            continue;
        }
        TEST_ASSERT_EQUAL_INT(7, sscanf(l, "%7s %d %d %d %d %7s %31s", holder, &memos, &ctx, &backlog, &pressure, rank, ad));
        TEST_ASSERT_EQUAL_INT(MF_ADV_MFG_LEN, mf_adv_mfg(holder[0] == '-' ? -1 : atoi(holder), (uint32_t)memos, (uint32_t)ctx, (uint32_t)backlog, pressure != 0, out));
        char hex[2 * MF_ADV_MFG_LEN + 1];

        for (int i = 0; i < MF_ADV_MFG_LEN; i++) {
            snprintf(hex + 2 * i, 3, "%02x", out[i]);
        }
        TEST_ASSERT_EQUAL_STRING_MESSAGE(ad, hex, l);
        TEST_ASSERT_EQUAL_UINT8_MESSAGE((uint8_t)strtol(rank, NULL, 16), out[6], l);
        rows++;
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT(10, rows);
    free(text);
}

static void test_the_device_works_out_the_manufacturer_data_from_what_it_holds(void)
{
    uint8_t out[MF_ADV_MFG_LEN];
    char cap[1024], status[2048];

    backlog_and_memo();
    mf_dev_adv_mfg(&dev, out);
    TEST_ASSERT_EQUAL_UINT8(0xFF, out[5]);                                 /* nothing holds it */
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_RANK_MEMO, out[6]);
    mf_dev_connect(&dev, "phone-1", 300000, cap, sizeof(cap), status, sizeof(status));
    mf_dev_adv_mfg(&dev, out);
    TEST_ASSERT_EQUAL_UINT8(0, out[5]);                                    /* a relay that connects joins the order */
    apply_json("{\"cmd\":\"set_order\",\"relays\":[\"tray\",\"phone-1\"],\"version\":1}", 300001);
    TEST_ASSERT_EQUAL_INT(1, mf_dev_holder_index(&dev));
    apply_json("{\"cmd\":\"set_order\",\"relays\":[\"tray\"],\"version\":2}", 300002);
    TEST_ASSERT_EQUAL_INT(1, mf_dev_holder_index(&dev));                   /* not in the list: one past it */
    apply_segcmd("mark_sent", 4, 0, 300003);
    mf_dev_adv_mfg(&dev, out);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_RANK_CONTEXT, out[6]);
    apply_segcmd("mark_sent", 1, 1, 300004);
    apply_segcmd("mark_sent", 1, 2, 300005);
    mf_dev_adv_mfg(&dev, out);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(MF_ADV_RANK_BACKLOG, out[6], "only the normal backlog is left");
    dev.policy.storage.warn_pct = 0;                                       /* the card is at or over the warn level */
    mf_dev_adv_mfg(&dev, out);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_RANK_PRESSURE, out[6]);
    apply_segcmd("mark_sent", 1, 0, 300006);
    apply_segcmd("mark_sent", 1, 3, 300007);
    mf_dev_adv_mfg(&dev, out);
    TEST_ASSERT_EQUAL_UINT8(MF_ADV_RANK_NOTHING, out[6]);
}

/* ---------------------------------------------------------------- the deletion chain over the protocol */

static void test_nothing_is_deleted_until_the_server_confirmed_it(void)
{
    mf_seg_t g;
    mf_seg_t out[64];

    backlog_and_memo();
    set_upload(MF_UPLOAD_IMMEDIATE);
    TEST_ASSERT_EQUAL_INT(5, offered(MF_PULL_CONNECT, 300000, out));
    apply_segcmd("mark_sent", 1, 0, 300001);
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&st, 1, 0, &g));
    TEST_ASSERT_EQUAL_UINT8(MF_SEG_SENT, g.state);
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, 1, 0));                 /* the audio is still on the wearable */
    TEST_ASSERT_EQUAL_INT64(0, mf_store_reclaim(&st));
    TEST_ASSERT_EQUAL_INT(4, offered(MF_PULL_CONNECT, 300002, out));      /* a sent segment is not offered again */
    apply_segcmd("confirm", 1, 0, 300003);                                /* the server confirmed it and the relay says so */
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&st, 1, 0, &g));
    TEST_ASSERT_EQUAL_UINT8(MF_SEG_CONFIRMED, g.state);                   /* confirmed, but deleting is a batch job: not on battery */
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, 1, 0));
    mf_dev_set_charging(&dev, true, 300005);                              /* the batched delete runs when the charger comes on */
    TEST_ASSERT_EQUAL_INT(-ENOENT, mf_store_find(&st, 1, 0, &g));
    /* a repeated confirm, or one for a segment already gone, is harmless: the relay retries until it sees the state */
    apply_segcmd("confirm", 1, 0, 300006);
}

/* ---------------------------------------------------------------- policy */

static void policy_command(const mf_policy_t *p, char *out, size_t cap)
{
    char body[4096];

    mf_policy_json(p, body, sizeof(body));
    snprintf(out, cap, "{\"cmd\":\"set_policy\",\"policy\":%s}", body);
}

static void test_a_changed_rule_applies_to_the_next_recording_not_the_one_in_progress(void)
{
    static char js[8192];
    mf_policy_t p;

    up();
    mf_dev_recording_started(&dev);                            /* a recording is running with rules version 1 */
    mf_policy_default(&p, 2);
    p.detector.threshold_db = 14;
    p.adv.steps[0].interval_ms = 250;
    p.upload.mode = MF_UPLOAD_CHARGING;
    policy_command(&p, js, sizeof(js));
    apply_json(js, 5000);
    TEST_ASSERT_EQUAL_UINT32(1, dev.policy.version);           /* the recording keeps its rules */
    TEST_ASSERT_EQUAL_UINT8(9, dev.policy.detector.threshold_db);
    TEST_ASSERT_EQUAL_UINT16(100, mf_dev_adv(&dev, 6000).interval_ms);
    dev.recording = false;                                     /* it ends; the next one starts */
    mf_dev_recording_started(&dev);
    TEST_ASSERT_EQUAL_UINT32(2, dev.policy.version);
    TEST_ASSERT_EQUAL_UINT8(14, dev.policy.detector.threshold_db);
    TEST_ASSERT_EQUAL_UINT8(MF_UPLOAD_CHARGING, dev.policy.upload.mode);
    TEST_ASSERT_EQUAL_UINT16(250, mf_dev_adv(&dev, 7000).interval_ms);
}

static void test_with_no_recording_in_progress_a_new_rule_applies_at_once(void)
{
    static char js[8192];
    mf_policy_t p;

    up();
    mf_policy_default(&p, 3);
    p.storage.warn_pct = 60;
    policy_command(&p, js, sizeof(js));
    apply_json(js, 1000);
    TEST_ASSERT_EQUAL_UINT32(3, dev.policy.version);
    TEST_ASSERT_EQUAL_UINT8(60, st.policy.warn_pct);           /* the storage core follows */
}

static void test_a_bad_policy_changes_nothing(void)
{
    mf_cmd_t c;
    const char *bad = fixture_text("invalid/policy_future_version.json");
    static char js[8192];

    up();
    snprintf(js, sizeof(js), "{\"cmd\":\"set_policy\",\"policy\":%s}", bad);
    TEST_ASSERT_LESS_THAN_INT(0, mf_cmd_parse(js, (int)strlen(js), &c));
    TEST_ASSERT_EQUAL_UINT32(1, dev.policy.version);
}

/* ---------------------------------------------------------------- the other commands */

static void test_set_time_corrects_the_clock_and_relay_order_keeps_four(void)
{
    char cap[1024], status[2048];

    up();
    apply_json("{\"cmd\":\"set_time\",\"wall_ms\":1700000000000}", 5000);
    mf_dev_status(&dev, 8000, status, sizeof(status));
    TEST_ASSERT_NOT_NULL(strstr(status, "\"at\":{\"clock_ms\":1700000003000,\"mono_ms\":8000}"));
    apply_json("{\"cmd\":\"set_order\",\"relays\":[\"a\",\"b\",\"c\",\"d\"],\"version\":2}", 9000);
    TEST_ASSERT_EQUAL_UINT8(4, dev.nrelays);
    TEST_ASSERT_EQUAL_STRING("d", dev.relays[3]);
    TEST_ASSERT_EQUAL_UINT32(2, dev.order_version);
    mf_dev_connect(&dev, "phone-1", 10000, cap, sizeof(cap), status, sizeof(status));
    apply_json("{\"cmd\":\"handover\",\"relay_id\":\"tray-home\"}", 11000);
    TEST_ASSERT_EQUAL_STRING("tray-home", dev.held_by);
    apply_json("{\"cmd\":\"release\"}", 12000);
    TEST_ASSERT_EQUAL_STRING("", dev.held_by);
}

static void test_format_only_runs_for_a_blank_or_foreign_card_after_confirmation(void)
{
    static const char fmt[] = "{\"cmd\":\"format_card\",\"confirmed\":true}";
    mf_cmd_t c;

    up();
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(fmt, sizeof(fmt) - 1, &c));
    TEST_ASSERT_EQUAL_INT(-EPERM, mf_dev_apply(&dev, &c, 1000));          /* a working card is never formatted by a command */
    sim_fill(&card, 0x5A);
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_FOREIGN, mf_store_mount(&st));
    dev.store = &st;
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &c, 2000));
    TEST_ASSERT_EQUAL_INT(MF_STORE_OK, st.state);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_advertising_schedule_matches_the_shared_table);
    RUN_TEST(test_the_send_order_matches_the_shared_table);
    RUN_TEST(test_advertising_backs_off_then_resets_on_speech_and_the_charger);
    RUN_TEST(test_a_sleep_cycle_is_five_seconds_on_and_fifty_five_off);
    RUN_TEST(test_a_connected_device_does_not_advertise_and_a_gone_relay_restarts_the_clock);
    RUN_TEST(test_after_a_memo_the_priority_schedule_runs_until_a_relay_acknowledges_it);
    RUN_TEST(test_acknowledging_one_of_two_memos_keeps_the_schedule_running);
    RUN_TEST(test_the_status_read_carries_the_pending_memo_but_the_advertisement_has_no_flag);
    RUN_TEST(test_priority_ready_is_sent_only_on_an_open_connection);
    RUN_TEST(test_a_memo_and_its_context_ignore_every_upload_policy_and_come_first);
    RUN_TEST(test_the_backlog_goes_oldest_first_under_the_immediate_policy);
    RUN_TEST(test_only_while_charging_and_manual_policies);
    RUN_TEST(test_bursts_send_the_backlog_only_when_due);
    RUN_TEST(test_an_offer_pages_through_the_list_a_pull_would_give);
    RUN_TEST(test_an_offer_follows_the_policy_and_only_its_first_page_counts_as_a_pull);
    RUN_TEST(test_the_offer_command_is_answered_with_the_note_of_the_first_page);
    RUN_TEST(test_the_manufacturer_data_is_the_shared_table);
    RUN_TEST(test_the_device_works_out_the_manufacturer_data_from_what_it_holds);
    RUN_TEST(test_nothing_is_deleted_until_the_server_confirmed_it);
    RUN_TEST(test_a_changed_rule_applies_to_the_next_recording_not_the_one_in_progress);
    RUN_TEST(test_with_no_recording_in_progress_a_new_rule_applies_at_once);
    RUN_TEST(test_a_bad_policy_changes_nothing);
    RUN_TEST(test_set_time_corrects_the_clock_and_relay_order_keeps_four);
    RUN_TEST(test_format_only_runs_for_a_blank_or_foreign_card_after_confirmation);
    return UNITY_END();
}
