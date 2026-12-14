/* the storage core on a simulated card, with power loss injected at every write.
 * On the host: a segment goes only after the server confirmed it, and a 32 GB card tracks 30 days of 8 hours. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "mf_crc32.h"
#include "mf_store.h"
#include "simcard.h"
#include "unity.h"

#define DEV "dk2-0001"
#define PKT 80u

typedef struct {
    simcard_t card;
    mf_store_t st;
    mf_store_cfg_t cfg;
} rig_t;

static rig_t R;

static void open_rig(uint64_t sectors, bool detect)
{
    memset(&R, 0, sizeof(R));
    sim_init(&R.card, sectors);
    if (detect) {
        sim_enable_detect(&R.card);
    }
    R.cfg = (mf_store_cfg_t){.memo_bytes = 64 * 1024, .slot_bytes = 16 * 1024};
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
}

static void remount(void)
{
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
}

static void fresh(uint64_t sectors)
{
    open_rig(sectors, false);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&R.st));
}

void setUp(void) {}
void tearDown(void)
{
    sim_free(&R.card);
}

static void pkt(uint8_t *b, uint32_t rec, uint32_t seq, uint32_t i)
{
    for (uint32_t k = 0; k < PKT; k++) {
        b[k] = (uint8_t)(rec * 31 + seq * 17 + i * 7 + k);
    }
}

static mf_stamp_t at(uint64_t ms)
{
    return (mf_stamp_t){.clock_ms = 1700000000000ull + ms, .mono_ms = ms};
}

/* Write one whole segment; returns the close result. */
static int write_seg(uint8_t lane, uint32_t rec, uint32_t seq, mf_class_t klass, uint64_t start_ms, uint32_t n, mf_seg_t *out)
{
    mf_seg_t g = {.rec = rec, .seq = seq, .klass = (uint8_t)klass, .start = at(start_ms)};
    uint8_t b[PKT];
    int r = mf_store_begin(&R.st, lane, &g);

    if (r < 0) {
        return r;
    }
    for (uint32_t i = 0; i < n; i++) {
        pkt(b, rec, seq, i);
        if ((r = mf_store_append(&R.st, lane, b, PKT)) < 0) {
            if (r == -ENOSPC) {
                mf_store_close(&R.st, lane, NULL, NULL);        /* the recorder stops: what was written stays a valid segment */
            }
            return r;
        }
    }
    return mf_store_close(&R.st, lane, NULL, out);
}

static int count_notes(uint8_t kind)
{
    mf_note_t n;
    int c = 0;

    while (mf_store_take_note(&R.st, &n)) {
        c += n.kind == kind;
    }
    return c;
}

/* ---------------------------------------------------------------- the voice fields of an entry */

static void test_the_voice_fields_of_a_segment_survive_a_remount_and_older_entries_read_as_none(void)
{
    mf_close_t info = {.has_memo = true, .pressed = at(5000), .released = at(5400)};
    mf_seg_t g = {.rec = 3, .seq = 0, .klass = MF_CLASS_INSTRUCTION, .start = at(5000)}, out, plain;
    uint8_t b[PKT];
    mf_seg_t list[8];
    int n;

    fresh(40000);
    info.packets = 4;
    info.voice.press = MF_PRESS_TRIPLE;
    info.voice.turn = 513;
    info.voice.nmarks = 3;
    strcpy(info.voice.action, "note-taker");
    strcpy(info.voice.thread_id, "thread:9");
    for (unsigned i = 0; i < MF_CUE_MARKS; i++) {
        info.voice.marks[i] = (mf_cue_mark_t){.at_ms = 100u * (i + 1), .len_ms = 410u + i};
    }
    TEST_ASSERT_EQUAL_INT(0, mf_store_begin(&R.st, MF_LANE_MEMO, &g));
    for (uint32_t i = 0; i < 4; i++) {
        pkt(b, 3, 0, i);
        TEST_ASSERT_EQUAL_INT(0, mf_store_append(&R.st, MF_LANE_MEMO, b, PKT));
    }
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_MEMO, &info, &out));
    TEST_ASSERT_EQUAL_UINT8(MF_PRESS_TRIPLE, out.voice.press);
    TEST_ASSERT_EQUAL_INT(0, write_seg(MF_LANE_AMBIENT, 4, 0, MF_CLASS_NORMAL, 9000, 4, &plain));
    remount();
    TEST_ASSERT_TRUE(mf_store_mount(&R.st) >= 0);
    n = mf_store_list(&R.st, list, 8);
    TEST_ASSERT_EQUAL_INT(2, n);
    for (int i = 0; i < n; i++) {
        if (list[i].rec == 3) {
            TEST_ASSERT_EQUAL_UINT8(MF_PRESS_TRIPLE, list[i].voice.press);
            TEST_ASSERT_EQUAL_UINT16(513, list[i].voice.turn);
            TEST_ASSERT_EQUAL_UINT8(3, list[i].voice.nmarks);
            TEST_ASSERT_EQUAL_STRING("note-taker", list[i].voice.action);
            TEST_ASSERT_EQUAL_STRING("thread:9", list[i].voice.thread_id);
            TEST_ASSERT_EQUAL_UINT32(300, list[i].voice.marks[2].at_ms);
            TEST_ASSERT_EQUAL_UINT32(412, list[i].voice.marks[2].len_ms);
        } else {
            TEST_ASSERT_EQUAL_UINT8(0, list[i].voice.press);          /* a segment with no voice fields has none, and its entry is still valid */
            TEST_ASSERT_EQUAL_STRING("", list[i].voice.action);
            TEST_ASSERT_EQUAL_UINT8(0, list[i].voice.nmarks);
        }
    }
}

/* ---------------------------------------------------------------- format and mount */

static void test_a_blank_card_is_reported_not_formatted(void)
{
    open_rig(40000, false);
    uint32_t before = sim_checksum(&R.card);

    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_UINT32(before, sim_checksum(&R.card));          /* nothing written without the owner's confirmation */
    TEST_ASSERT_EQUAL_INT(MF_STORE_BLANK, R.st.state);
    TEST_ASSERT_EQUAL_INT(-ENODEV, mf_store_begin(&R.st, 0, &(mf_seg_t){0}));
    sim_fill(&R.card, 0xFF);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&R.st));
}

static void test_a_foreign_card_is_reported_not_formatted(void)
{
    open_rig(40000, false);
    sim_fill(&R.card, 0x5A);
    uint32_t before = sim_checksum(&R.card);

    TEST_ASSERT_EQUAL_INT(MF_MOUNT_FOREIGN, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_UINT32(before, sim_checksum(&R.card));
}

static void test_a_ring_of_another_wearable_is_foreign(void)
{
    fresh(40000);
    mf_store_init(&R.st, &R.card.hw, "dk2-9999", &R.cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_FOREIGN, mf_store_mount(&R.st));
    remount();
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
}

static void test_format_after_confirmation_replaces_a_foreign_card(void)
{
    open_rig(40000, false);
    sim_fill(&R.card, 0x5A);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_FOREIGN, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&R.st));
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 10, NULL));
    remount();
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
}

static void test_reformatting_does_not_resurrect_old_segments(void)
{
    fresh(40000);
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 10, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&R.st));
    remount();
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
    mf_seg_t all[4];
    TEST_ASSERT_EQUAL_INT(0, mf_store_list(&R.st, all, 4));
}

/* ---------------------------------------------------------------- segments and states */

static void test_segments_round_trip_with_their_hash(void)
{
    mf_seg_t g, back;
    uint8_t buf[PKT + MF_PACKET_HEADER];

    fresh(40000);
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 7, 3, MF_CLASS_NORMAL, 1000, 25, &g));
    TEST_ASSERT_EQUAL_UINT32(25, g.packets);
    TEST_ASSERT_EQUAL_UINT32(500, g.length_ms);
    TEST_ASSERT_EQUAL_UINT32(25 * (PKT + MF_PACKET_HEADER), g.length_bytes);
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 7, 3));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 7, 3, &back));
    TEST_ASSERT_EQUAL_MEMORY(g.sha256, back.sha256, 32);
    TEST_ASSERT_EQUAL_INT((int)sizeof(buf), mf_store_read(&R.st, 7, 3, 0, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_UINT8(PKT, buf[0]);
    TEST_ASSERT_EQUAL_UINT8(0, buf[2]);          /* the counter */
    TEST_ASSERT_EQUAL_UINT8((uint8_t)(7 * 31 + 3 * 17), buf[MF_PACKET_HEADER]);
    TEST_ASSERT_EQUAL_INT(0, mf_store_read(&R.st, 7, 3, g.length_bytes, buf, 4));
}

static void test_state_only_moves_forward(void)
{
    mf_seg_t g;

    fresh(40000);
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 5, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 1, 0, MF_SEG_SENT));
    TEST_ASSERT_EQUAL_INT(-EINVAL, mf_store_set_state(&R.st, 1, 0, MF_SEG_NEW));
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 1, 0, MF_SEG_CONFIRMED));
    TEST_ASSERT_EQUAL_INT(-EINVAL, mf_store_set_state(&R.st, 1, 0, MF_SEG_SENT));
    TEST_ASSERT_EQUAL_INT(-ENOENT, mf_store_set_state(&R.st, 9, 9, MF_SEG_SENT));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 1, 0, &g));
    TEST_ASSERT_EQUAL_UINT8(MF_SEG_CONFIRMED, g.state);
}

static void test_only_confirmed_segments_are_deleted_and_only_from_the_front(void)
{
    mf_seg_t all[8];

    fresh(40000);
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, i, MF_CLASS_NORMAL, i * 1000, 20, NULL));
    }
    TEST_ASSERT_EQUAL_INT64(0, mf_store_reclaim(&R.st));                       /* all new: nothing may go */
    for (uint32_t i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 1, i, MF_SEG_SENT));
    }
    TEST_ASSERT_EQUAL_INT64(0, mf_store_reclaim(&R.st));                       /* sent is kept: the relay holds the only other copy */
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 1, 1, MF_SEG_CONFIRMED));
    TEST_ASSERT_EQUAL_INT64(0, mf_store_reclaim(&R.st));                       /* confirmed but not first in line */
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 1, 0, MF_SEG_CONFIRMED));
    int64_t freed = mf_store_reclaim(&R.st);
    TEST_ASSERT_EQUAL_INT64(2 * 20 * (PKT + MF_PACKET_HEADER), freed);
    TEST_ASSERT_EQUAL_INT(1, mf_store_list(&R.st, all, 8));
    TEST_ASSERT_EQUAL_UINT32(2, all[0].seq);
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 1, 2));
}

static void test_state_class_and_anchor_survive_a_remount(void)
{
    mf_seg_t g = {.rec = 5, .seq = 0, .klass = MF_CLASS_NORMAL, .start = at(100)};
    mf_close_t info = {.has_span = true, .span_start_ms = 40, .span_end_ms = 120, .has_anchor = true, .wall_start_ms = 1700000000100ull};
    uint8_t b[PKT];

    fresh(40000);
    mf_store_begin(&R.st, 0, &g);
    for (uint32_t i = 0; i < 10; i++) {
        pkt(b, 5, 0, i);
        mf_store_append(&R.st, 0, b, PKT);
    }
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, 0, &info, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_class(&R.st, 5, 0, MF_CLASS_CONTEXT, 9));
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 5, 0, MF_SEG_SENT));
    remount();
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 5, 0, &g));
    TEST_ASSERT_EQUAL_UINT8(MF_CLASS_CONTEXT, g.klass);
    TEST_ASSERT_EQUAL_UINT32(9, g.context_for);
    TEST_ASSERT_EQUAL_UINT8(MF_SEG_SENT, g.state);
    TEST_ASSERT_EQUAL_UINT32(40, g.span_start_ms);
    TEST_ASSERT_EQUAL_UINT32(120, g.span_end_ms);
    TEST_ASSERT_TRUE(g.flags & MF_SEGF_HAS_ANCHOR);
    TEST_ASSERT_EQUAL_UINT64(1700000000100ull, g.wall_start_ms);
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 5, 0));
}

static void test_a_memo_is_written_while_the_ambient_recorder_runs(void)
{
    mf_seg_t amb = {.rec = 1, .seq = 0, .klass = MF_CLASS_NORMAL, .start = at(0)};
    mf_seg_t memo = {.rec = 2, .seq = 0, .klass = MF_CLASS_INSTRUCTION, .start = at(500)};
    mf_close_t mi = {.has_memo = true, .pressed = at(500), .released = at(900)};
    uint8_t b[PKT];
    mf_seg_t all[4];

    fresh(40000);
    mf_store_begin(&R.st, MF_LANE_AMBIENT, &amb);
    mf_store_begin(&R.st, MF_LANE_MEMO, &memo);
    for (uint32_t i = 0; i < 40; i++) {
        pkt(b, 1, 0, i);
        TEST_ASSERT_EQUAL_INT(0, mf_store_append(&R.st, MF_LANE_AMBIENT, b, PKT));
        pkt(b, 2, 0, i);
        TEST_ASSERT_EQUAL_INT(0, mf_store_append(&R.st, MF_LANE_MEMO, b, PKT));
    }
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_MEMO, &mi, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 1, 0));
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 2, 0));
    TEST_ASSERT_EQUAL_INT(2, mf_store_list(&R.st, all, 4));
    TEST_ASSERT_EQUAL_UINT32(1, all[0].rec);            /* oldest start first */
    TEST_ASSERT_TRUE(all[1].flags & MF_SEGF_HAS_MEMO);
}

/* ---------------------------------------------------------------- power loss */

/* A scenario that touches every kind of write: appends across sector edges, closes, state changes, class marking, reclaim, a memo. */
typedef struct {
    uint32_t rec, seq;
    uint8_t sha[32];
} closed_t;

static closed_t CLOSED[16];
static int NCLOSED;

static void note_closed(const mf_seg_t *g)
{
    CLOSED[NCLOSED].rec = g->rec;
    CLOSED[NCLOSED].seq = g->seq;
    memcpy(CLOSED[NCLOSED].sha, g->sha256, 32);
    NCLOSED++;
}

static void scenario(void)
{
    mf_seg_t g;

    NCLOSED = 0;
    if (write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 37, &g) == 0) {
        note_closed(&g);
    }
    if (write_seg(0, 1, 1, MF_CLASS_NORMAL, 1000, 41, &g) == 0) {
        note_closed(&g);
    }
    mf_store_set_state(&R.st, 1, 0, MF_SEG_SENT);
    mf_store_set_state(&R.st, 1, 0, MF_SEG_CONFIRMED);
    mf_store_set_class(&R.st, 1, 1, MF_CLASS_CONTEXT, 3);
    mf_store_reclaim(&R.st);
    if (write_seg(1, 3, 0, MF_CLASS_INSTRUCTION, 2500, 23, &g) == 0) {
        note_closed(&g);
    }
    /* an open segment with a sync part way through, then the cut */
    mf_seg_t o = {.rec = 4, .seq = 0, .klass = MF_CLASS_NORMAL, .start = at(3000)};
    uint8_t b[PKT];

    if (mf_store_begin(&R.st, 0, &o) == 0) {
        for (uint32_t i = 0; i < 30; i++) {
            pkt(b, 4, 0, i);
            mf_store_append(&R.st, 0, b, PKT);
            if (i == 14) {
                mf_store_sync(&R.st);
            }
        }
    }
}

static int dry_run_writes(void)
{
    fresh(40000);
    uint64_t base = R.card.writes + R.card.syncs;       /* a cut can land on a write or on a sync */

    scenario();
    int n = (int)(R.card.writes + R.card.syncs - base);

    sim_free(&R.card);
    return n;
}

static void check_after_cut(int cut_at, sim_cut_t mode, uint32_t seed)
{
    mf_seg_t g;
    mf_seg_t all[16];

    sim_power_cut(&R.card, mode, seed);
    sim_power_on(&R.card);
    remount();
    mf_mount_t m = mf_store_mount(&R.st);

    TEST_ASSERT_EQUAL_INT_MESSAGE(MF_MOUNT_OK, m, "mount after power loss");
    int n = mf_store_list(&R.st, all, 16);

    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, n);
    for (int i = 0; i < n; i++) {                       /* nothing listed is damaged */
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, mf_store_verify(&R.st, all[i].rec, all[i].seq), "listed segment fails its hash");
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, all[i].flags & MF_SEGF_OPEN, "an open segment survived mount");
    }
    /* a segment whose close returned success before the cut is there, intact, unless its state change was also made and reclaimed */
    for (int i = 0; i < NCLOSED; i++) {
        int r = mf_store_find(&R.st, CLOSED[i].rec, CLOSED[i].seq, &g);
        bool reclaimed = CLOSED[i].rec == 1 && CLOSED[i].seq == 0;     /* the scenario confirmed and reclaimed this one */

        if (r == -ENOENT && reclaimed) {
            continue;
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, r, "a closed segment was lost");
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(CLOSED[i].sha, g.sha256, 32, "a closed segment changed");
    }
    /* recording goes on, and what was already there is not written over (both lanes) */
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, write_seg(0, 9, 0, MF_CLASS_NORMAL, 99999, 45, NULL), "recording after repair");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, write_seg(1, 9, 1, MF_CLASS_INSTRUCTION, 99999, 45, NULL), "memo after repair");
    for (int i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, mf_store_verify(&R.st, all[i].rec, all[i].seq), "a segment was written over after the repair");
    }
    (void)cut_at;
}

static void test_power_loss_at_every_write_in_every_mode_loses_no_closed_segment(void)
{
    int total = dry_run_writes();
    static const sim_cut_t modes[] = {CUT_LOSE_ALL, CUT_KEEP_ALL, CUT_RANDOM, CUT_TORN_LAST};

    TEST_ASSERT_GREATER_THAN_INT(30, total);
    for (int cut = 0; cut <= total; cut++) {
        for (unsigned mi = 0; mi < 4; mi++) {
            for (uint32_t seed = 1; seed <= (modes[mi] == CUT_RANDOM ? 3u : 1u); seed++) {
                fresh(40000);
                R.card.fail_after = cut;                /* the card dies at this write */
                scenario();
                check_after_cut(cut, modes[mi], seed);
                sim_free(&R.card);
            }
        }
    }
}

static void test_an_open_segment_is_recovered_up_to_the_last_sync(void)
{
    mf_seg_t o = {.rec = 4, .seq = 0, .klass = MF_CLASS_NORMAL, .start = at(0)}, g;
    uint8_t b[PKT];

    fresh(40000);
    mf_store_begin(&R.st, 0, &o);
    for (uint32_t i = 0; i < 50; i++) {
        pkt(b, 4, 0, i);
        mf_store_append(&R.st, 0, b, PKT);
        if (i == 29 || i == 39) {
            mf_store_sync(&R.st);       /* a cursor becomes durable at the next sync, so the claim of the first is safe after the second */
        }
    }
    sim_power_cut(&R.card, CUT_LOSE_ALL, 1);
    sim_power_on(&R.card);
    remount();
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 4, 0, &g));
    TEST_ASSERT_TRUE(g.flags & MF_SEGF_RECOVERED);
    TEST_ASSERT_EQUAL_UINT32(30, g.packets);              /* the 30 that were synced, no more, no fewer */
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 4, 0));
    /* recording goes on after the repair */
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 5, 0, MF_CLASS_NORMAL, 9000, 12, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 5, 0));
}

static void test_a_torn_cursor_falls_back_to_the_previous_one(void)
{
    fresh(40000);
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 30, NULL));
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, 1, MF_CLASS_NORMAL, 1000, 30, NULL));
    uint32_t seq = R.st.cursor_seq;
    uint8_t b[MF_SECTOR];

    R.card.hw.read(R.card.hw.ctx, 1 + (seq % MF_CURSOR_SLOTS), b, 1);
    b[20] ^= 0xFF;                                         /* tear the newest cursor */
    R.card.hw.write(R.card.hw.ctx, 1 + (seq % MF_CURSOR_SLOTS), b, 1);
    remount();
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
    mf_seg_t all[4];
    int n = mf_store_list(&R.st, all, 4);

    TEST_ASSERT_GREATER_OR_EQUAL_INT(1, n);                /* the older cursor claims less, never more */
    for (int i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, all[i].rec, all[i].seq));
    }
}

/* ---------------------------------------------------------------- storage full */

static int fill_until_refused(uint32_t rec, uint32_t *segs_written)
{
    int r = 0;
    uint32_t seq = 0;

    while (r == 0 && seq < 2000) {
        r = write_seg(0, rec, seq, MF_CLASS_NORMAL, seq * 100ull, 200, NULL);
        if (r == 0) {
            seq++;
        }
    }
    *segs_written = seq;
    return r;
}

static void test_full_with_the_stop_policy_never_overwrites_and_still_takes_a_memo(void)
{
    uint32_t n;
    mf_seg_t all[512];

    fresh(2400);
    R.st.policy = (mf_store_policy_t){.warn_pct = 80, .full_pct = 95, .on_full = MF_ON_FULL_STOP};
    TEST_ASSERT_EQUAL_INT(-ENOSPC, fill_until_refused(1, &n));
    TEST_ASSERT_GREATER_THAN_UINT32(2, n);
    TEST_ASSERT_EQUAL_INT(MF_STORE_FULL, R.st.state);
    TEST_ASSERT_EQUAL_INT(1, count_notes(MF_NOTE_FULL) > 0 ? 1 : 0);
    mf_store_stats_t st;
    mf_store_stats(&R.st, &st);
    TEST_ASSERT_EQUAL_UINT32(0, st.lost);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(90, st.used_pct);
    int cnt = mf_store_list(&R.st, all, 512);
    TEST_ASSERT_GREATER_OR_EQUAL_INT((int)n, cnt);                 /* every earlier segment is still there */
    for (uint32_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 1, i));
    }
    /* a memo is never refused for space: it has its own lane */
    TEST_ASSERT_EQUAL_INT(0, write_seg(MF_LANE_MEMO, 99, 0, MF_CLASS_INSTRUCTION, 99999, 100, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 99, 0));
}

static void test_confirming_frees_space_and_recording_resumes(void)
{
    uint32_t n;

    fresh(2400);
    TEST_ASSERT_EQUAL_INT(-ENOSPC, fill_until_refused(1, &n));
    for (uint32_t i = 0; i < n; i++) {
        mf_store_set_state(&R.st, 1, i, MF_SEG_CONFIRMED);
    }
    TEST_ASSERT_GREATER_THAN_INT64(0, mf_store_reclaim(&R.st));
    TEST_ASSERT_EQUAL_INT(MF_STORE_OK, R.st.state);
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 2, 0, MF_CLASS_NORMAL, 0, 50, NULL));
}

static void test_a_warning_goes_to_the_relay_at_80_percent(void)
{
    uint32_t n;

    fresh(2400);
    fill_until_refused(1, &n);
    mf_note_t note;
    int warns = 0;

    while (mf_store_take_note(&R.st, &note)) {
        if (note.kind == MF_NOTE_WARN) {
            warns++;
            TEST_ASSERT_GREATER_OR_EQUAL_UINT8(80, note.used_pct);
        }
    }
    TEST_ASSERT_EQUAL_INT(1, warns);
}

static void test_overwrite_policy_takes_confirmed_then_sent_then_names_what_it_lost(void)
{
    uint32_t n = 0;
    mf_seg_t g;

    fresh(2400);
    TEST_ASSERT_EQUAL_INT(-ENOSPC, fill_until_refused(1, &n));      /* the stop policy, until it is full */
    TEST_ASSERT_GREATER_THAN_UINT32(10, n);
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 1, 0, MF_SEG_CONFIRMED));
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 1, 1, MF_SEG_SENT));
    R.st.policy = (mf_store_policy_t){.warn_pct = 80, .full_pct = 95, .on_full = MF_ON_FULL_OVERWRITE_CONFIRMED};
    count_notes(0);
    for (uint32_t seq = 100; seq < 102; seq++) {
        TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, seq, MF_CLASS_NORMAL, seq * 100ull, 200, NULL));
    }
    mf_store_stats_t st;
    mf_store_stats(&R.st, &st);
    TEST_ASSERT_EQUAL_UINT32(0, st.lost);                  /* the confirmed and the sent were enough */
    /* now nothing confirmed or sent is left in front: unconfirmed audio goes, and each loss is named */
    for (uint32_t seq = 200; seq < 215; seq++) {
        TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, seq, MF_CLASS_NORMAL, seq * 100ull, 200, NULL));
    }
    mf_store_stats(&R.st, &st);
    TEST_ASSERT_GREATER_THAN_UINT32(0, st.lost);
    mf_note_t note;
    uint32_t named = 0;

    while (mf_store_take_note(&R.st, &note)) {
        if (note.kind == MF_NOTE_LOST) {
            named++;
            TEST_ASSERT_EQUAL_UINT32(1, note.rec);
            TEST_ASSERT_LESS_THAN_INT(0, mf_store_read(&R.st, note.rec, note.seq, 0, (uint8_t[4]){0}, 4));   /* the audio is gone */
        }
    }
    TEST_ASSERT_EQUAL_UINT32(st.lost, named);
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 1, 214, &g));
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 1, 214));
}

static void test_a_memo_nobody_has_is_never_overwritten(void)
{
    int r = 0;
    uint32_t seq = 0;

    fresh(2400);
    while (r == 0 && seq < 100) {
        r = write_seg(MF_LANE_MEMO, 50, seq, MF_CLASS_INSTRUCTION, seq * 100ull, 100, NULL);
        if (r == 0) {
            seq++;
        }
    }
    TEST_ASSERT_EQUAL_INT(-ENOSPC, r);                      /* the memo lane is small; it refuses rather than eat a memo */
    for (uint32_t i = 0; i < seq; i++) {
        TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 50, i));
    }
}

/* ---------------------------------------------------------------- the card goes and comes back */

static void test_a_card_with_no_detect_line_shows_up_as_io_errors_and_is_remounted(void)
{
    mf_seg_t g = {.rec = 1, .seq = 0, .klass = MF_CLASS_NORMAL, .start = at(0)};
    uint8_t b[PKT];
    mf_note_t n;
    int gaps = 0, ioerr = 0;

    fresh(40000);
    mf_store_tick(&R.st, 1000);
    mf_store_begin(&R.st, 0, &g);
    for (uint32_t i = 0; i < 20; i++) {
        pkt(b, 1, 0, i);
        mf_store_append(&R.st, 0, b, PKT);
    }
    mf_store_sync(&R.st);
    mf_store_tick(&R.st, 5000);
    R.card.dead = true;                                     /* the card is pulled: every access fails, nothing says why */
    pkt(b, 1, 0, 99);
    for (int i = 0; i < 200 && mf_store_append(&R.st, 0, b, PKT) == 0; i++) {
    }
    TEST_ASSERT_EQUAL_INT(MF_STORE_IO_ERROR, R.st.state);
    TEST_ASSERT_EQUAL_INT(-EIO, mf_store_append(&R.st, 0, b, PKT));
    TEST_ASSERT_EQUAL_INT(MF_STORE_IO_ERROR, mf_store_poll_card(&R.st));      /* still gone */
    sim_power_cut(&R.card, CUT_LOSE_ALL, 1);
    sim_power_on(&R.card);                                  /* put back */
    mf_store_tick(&R.st, 9000);
    TEST_ASSERT_EQUAL_INT(MF_STORE_OK, mf_store_poll_card(&R.st));
    while (mf_store_take_note(&R.st, &n)) {
        gaps += n.kind == MF_NOTE_GAP;
        ioerr += n.kind == MF_NOTE_IO_ERROR;
        if (n.kind == MF_NOTE_GAP) {
            TEST_ASSERT_EQUAL_UINT64(5000, n.from_mono_ms);
            TEST_ASSERT_EQUAL_UINT64(9000, n.to_mono_ms);
        }
    }
    TEST_ASSERT_EQUAL_INT(1, ioerr);
    TEST_ASSERT_EQUAL_INT(1, gaps);                         /* the gap is logged with its times */
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 1, 0)); /* what was synced before is there */
}

static void test_a_pulled_card_with_detect_gives_no_storage_and_the_same_card_returns(void)
{
    mf_note_t n;
    int none = 0;

    open_rig(40000, true);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&R.st));
    mf_store_format(&R.st);
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 20, NULL));
    R.card.present = false;
    TEST_ASSERT_EQUAL_INT(MF_STORE_NO_STORAGE, mf_store_poll_card(&R.st));
    TEST_ASSERT_EQUAL_INT(-ENODEV, write_seg(0, 1, 1, MF_CLASS_NORMAL, 0, 5, NULL));
    R.card.present = true;
    TEST_ASSERT_EQUAL_INT(MF_STORE_OK, mf_store_poll_card(&R.st));
    while (mf_store_take_note(&R.st, &n)) {
        none += n.kind == MF_NOTE_NO_STORAGE;
    }
    TEST_ASSERT_EQUAL_INT(1, none);
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 1, 0));
}

/* The SD rule of Omi commit cb00122c2: a card that is there and does not mount is not remounted at every poll. */
static void test_a_card_that_will_not_mount_is_tried_after_1_2_4_seconds_and_so_on_up_to_60(void)
{
    static const uint64_t want_gap_ms[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000, 60000};
    uint64_t at_ms[16];
    unsigned n = 0;
    uint8_t last = 0;

    open_rig(40000, false);
    mf_store_mount(&R.st);
    mf_store_format(&R.st);
    R.card.dead = true;                                     /* in its slot, and every access fails */
    R.st.state = MF_STORE_IO_ERROR;                         /* what the first failed access leaves */
    for (uint64_t t = 100000; t < 100000 + 400000 && n < 16; t += 100) {
        mf_store_tick(&R.st, t);
        TEST_ASSERT_EQUAL_INT(MF_STORE_IO_ERROR, mf_store_poll_card(&R.st));
        if (R.st.mount_fails != last) {
            last = R.st.mount_fails;
            at_ms[n++] = t;
        }
    }
    TEST_ASSERT_TRUE(n >= 10);
    TEST_ASSERT_EQUAL_UINT64(100000, at_ms[0]);             /* the first try is at once */
    for (unsigned i = 0; i < sizeof(want_gap_ms) / sizeof(want_gap_ms[0]); i++) {
        TEST_ASSERT_EQUAL_UINT64(want_gap_ms[i], at_ms[i + 1] - at_ms[i]);
    }
}

static void test_a_card_that_comes_back_is_mounted_at_its_next_try_and_the_wait_starts_over(void)
{
    uint64_t t = 50000;

    open_rig(40000, false);
    mf_store_mount(&R.st);
    mf_store_format(&R.st);
    R.card.dead = true;
    R.st.state = MF_STORE_IO_ERROR;
    for (int i = 0; i < 4; i++) {                           /* four failed tries, each at the end of the wait before it; the wait after the fourth is 8 s */
        mf_store_tick(&R.st, t);
        TEST_ASSERT_EQUAL_INT(MF_STORE_IO_ERROR, mf_store_poll_card(&R.st));
        t += MF_MOUNT_RETRY_MIN_MS << i;
    }
    TEST_ASSERT_EQUAL_UINT8(4, R.st.mount_fails);
    sim_power_cut(&R.card, CUT_LOSE_ALL, 1);
    sim_power_on(&R.card);                                  /* the card is back, and no poll tries before its time (t) */
    mf_store_tick(&R.st, t - 1);
    TEST_ASSERT_EQUAL_INT(MF_STORE_IO_ERROR, mf_store_poll_card(&R.st));
    mf_store_tick(&R.st, t);
    TEST_ASSERT_EQUAL_INT(MF_STORE_OK, mf_store_poll_card(&R.st));
    TEST_ASSERT_EQUAL_UINT8(0, R.st.mount_fails);
}

static void test_a_card_pulled_out_and_put_back_is_mounted_at_once_whatever_the_wait(void)
{
    open_rig(40000, true);
    mf_store_mount(&R.st);
    mf_store_format(&R.st);
    R.card.dead = true;
    R.st.state = MF_STORE_IO_ERROR;
    for (uint64_t t = 1000; t < 100000; t += 1000) {        /* the wait has grown to its limit */
        mf_store_tick(&R.st, t);
        mf_store_poll_card(&R.st);
    }
    TEST_ASSERT_TRUE(R.st.mount_fails >= 6);
    mf_store_tick(&R.st, 100000);
    R.card.present = false;
    TEST_ASSERT_EQUAL_INT(MF_STORE_NO_STORAGE, mf_store_poll_card(&R.st));
    sim_power_cut(&R.card, CUT_LOSE_ALL, 1);
    sim_power_on(&R.card);
    R.card.present = true;
    mf_store_tick(&R.st, 100001);                           /* a new card is not made to wait for the old one's schedule */
    TEST_ASSERT_EQUAL_INT(MF_STORE_OK, mf_store_poll_card(&R.st));
}

static void test_a_blank_replacement_card_waits_for_the_owner(void)
{
    simcard_t other;

    open_rig(40000, true);
    mf_store_mount(&R.st);
    mf_store_format(&R.st);
    write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 20, NULL);
    sim_init(&other, 40000);
    sim_enable_detect(&other);
    R.card.present = false;
    mf_store_poll_card(&R.st);
    sim_swap(&R.card, &other);                              /* a different, blank card goes in */
    R.card.present = true;
    uint32_t before = sim_checksum(&R.card);

    TEST_ASSERT_EQUAL_INT(MF_STORE_BLANK, mf_store_poll_card(&R.st));
    TEST_ASSERT_EQUAL_UINT32(before, sim_checksum(&R.card));  /* not formatted by itself */
    TEST_ASSERT_TRUE(write_seg(0, 2, 0, MF_CLASS_NORMAL, 0, 5, NULL) != 0);
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&R.st));       /* after the owner confirmed in the app */
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 2, 0, MF_CLASS_NORMAL, 0, 5, NULL));
    sim_free(&other);
}

/* ---------------------------------------------------------------- ring format version 1 */

static void put32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
}

static void write_v1(simcard_t *c, uint32_t segs, uint32_t acked_mask)
{
    uint8_t h[MF_SECTOR] = {0};
    static uint8_t tab[8 * MF_SECTOR];

    put32(h, 0x474E524Fu);
    put32(h + 4, 1);
    put32(h + 8, 512);
    put32(h + 12, 256);
    put32(h + 16, 20000 * 512);
    put32(h + 32, mf_crc32(0, h, 32));
    c->hw.write(c->hw.ctx, 0, h, 1);
    memset(tab, 0, sizeof(tab));
    put32(tab, 0x47535247u);
    put32(tab + 4, 7);
    put32(tab + 8, segs);
    for (uint32_t i = 0; i < segs; i++) {
        put32(tab + 16 + 24 * i + 16, 1000);                /* length */
        put32(tab + 16 + 24 * i + 20, (acked_mask >> i) & 1u);
    }
    put32(tab + sizeof(tab) - 4, mf_crc32(0, tab, sizeof(tab) - 4));
    c->hw.write(c->hw.ctx, 65, tab, 8);
}

static void test_a_version_1_ring_is_upgraded_only_after_everything_in_it_is_synced(void)
{
    open_rig(40000, false);
    write_v1(&R.card, 3, 0x5);                              /* three segments, the middle one never synced */
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_V1, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(1, mf_store_v1_unsynced(&R.st));
    uint32_t before = sim_checksum(&R.card);

    TEST_ASSERT_EQUAL_INT(-EBUSY, mf_store_upgrade_v1(&R.st));
    TEST_ASSERT_EQUAL_UINT32(before, sim_checksum(&R.card));  /* never wiped with unsynced audio */
    write_v1(&R.card, 3, 0x7);                              /* the phone synced the rest */
    TEST_ASSERT_EQUAL_INT(0, mf_store_v1_unsynced(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_upgrade_v1(&R.st));
    remount();
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
}

/* ---------------------------------------------------------------- capacity */

static void test_a_64_gb_card_gets_a_table_for_23000_segments_and_formats_cheaply(void)
{
    uint64_t sectors = 64ull * 1000 * 1000 * 1000 / MF_SECTOR;

    open_rig(sectors, false);
    R.cfg = (mf_store_cfg_t){0};                            /* the defaults, as shipped */
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&R.st));
    TEST_ASSERT_GREATER_THAN_UINT32(23000, R.st.lane[MF_LANE_AMBIENT].slots);
    TEST_ASSERT_GREATER_THAN_UINT64(60ull * 1000 * 1000 * 1000, R.st.lane[MF_LANE_AMBIENT].data_bytes);
    TEST_ASSERT_LESS_THAN_UINT64(5, R.card.writes);         /* a header and a cursor: the table is not zeroed */
    /* the data area starts past a table of 2 sectors a slot: about 1 MB of table per GB of audio, nothing on a 64 GB card */
    TEST_ASSERT_LESS_THAN_UINT64(100ull * 1024 * 1024 / MF_SECTOR, R.st.lane[MF_LANE_AMBIENT].data_start);
    TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, 0, MF_CLASS_NORMAL, 0, 100, NULL));
    remount();
    R.cfg = (mf_store_cfg_t){0};
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 1, 0));
}

static void test_a_32_gb_card_tracks_thirty_days_of_eight_hours_without_a_relay(void)
{
    /* 30 days x 8 h of speech in 10 minute segments is 1,440 segments and about 3.6 GB; a 32 GB card holds about 2,000 hours. */
    uint64_t sectors = 32ull * 1000 * 1000 * 1000 / MF_SECTOR;
    mf_store_stats_t st;
    uint64_t need = 30ull * 8 * 15 * 1000 * 1000;           /* bytes of audio at about 15 MB an hour */

    open_rig(sectors, false);
    R.cfg = (mf_store_cfg_t){.memo_bytes = 0, .slot_bytes = 0};
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&R.st));
    TEST_ASSERT_GREATER_THAN_UINT64(need * 8, R.st.lane[MF_LANE_AMBIENT].data_bytes);   /* room for months more */
    for (uint32_t i = 0; i < 1440; i++) {
        TEST_ASSERT_EQUAL_INT(0, write_seg(0, 1, i, MF_CLASS_NORMAL, i * 600000ull, 3, NULL));
    }
    mf_store_stats(&R.st, &st);
    TEST_ASSERT_EQUAL_UINT32(1440, st.unconfirmed);         /* every one tracked, none lost, none confirmed without a relay */
    TEST_ASSERT_EQUAL_UINT32(0, st.lost);
    TEST_ASSERT_EQUAL_UINT8(0, st.used_pct);
    TEST_ASSERT_EQUAL_INT(MF_STORE_OK, st.state);
    remount();
    R.cfg = (mf_store_cfg_t){0};
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
    mf_store_stats(&R.st, &st);
    TEST_ASSERT_EQUAL_UINT32(1440, st.unconfirmed);         /* and still there after a restart */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_voice_fields_of_a_segment_survive_a_remount_and_older_entries_read_as_none);
    RUN_TEST(test_a_blank_card_is_reported_not_formatted);
    RUN_TEST(test_a_foreign_card_is_reported_not_formatted);
    RUN_TEST(test_a_ring_of_another_wearable_is_foreign);
    RUN_TEST(test_format_after_confirmation_replaces_a_foreign_card);
    RUN_TEST(test_reformatting_does_not_resurrect_old_segments);
    RUN_TEST(test_segments_round_trip_with_their_hash);
    RUN_TEST(test_state_only_moves_forward);
    RUN_TEST(test_only_confirmed_segments_are_deleted_and_only_from_the_front);
    RUN_TEST(test_state_class_and_anchor_survive_a_remount);
    RUN_TEST(test_a_memo_is_written_while_the_ambient_recorder_runs);
    RUN_TEST(test_power_loss_at_every_write_in_every_mode_loses_no_closed_segment);
    RUN_TEST(test_an_open_segment_is_recovered_up_to_the_last_sync);
    RUN_TEST(test_a_torn_cursor_falls_back_to_the_previous_one);
    RUN_TEST(test_full_with_the_stop_policy_never_overwrites_and_still_takes_a_memo);
    RUN_TEST(test_confirming_frees_space_and_recording_resumes);
    RUN_TEST(test_a_warning_goes_to_the_relay_at_80_percent);
    RUN_TEST(test_overwrite_policy_takes_confirmed_then_sent_then_names_what_it_lost);
    RUN_TEST(test_a_memo_nobody_has_is_never_overwritten);
    RUN_TEST(test_a_card_with_no_detect_line_shows_up_as_io_errors_and_is_remounted);
    RUN_TEST(test_a_pulled_card_with_detect_gives_no_storage_and_the_same_card_returns);
    RUN_TEST(test_a_card_that_will_not_mount_is_tried_after_1_2_4_seconds_and_so_on_up_to_60);
    RUN_TEST(test_a_card_that_comes_back_is_mounted_at_its_next_try_and_the_wait_starts_over);
    RUN_TEST(test_a_card_pulled_out_and_put_back_is_mounted_at_once_whatever_the_wait);
    RUN_TEST(test_a_blank_replacement_card_waits_for_the_owner);
    RUN_TEST(test_a_version_1_ring_is_upgraded_only_after_everything_in_it_is_synced);
    RUN_TEST(test_a_64_gb_card_gets_a_table_for_23000_segments_and_formats_cheaply);
    RUN_TEST(test_a_32_gb_card_tracks_thirty_days_of_eight_hours_without_a_relay);
    return UNITY_END();
}
