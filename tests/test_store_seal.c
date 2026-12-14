/* the storage core with sealing on. A card read in a PC holds no packet, the round trip through the ring
 * for the server and the phone, a power loss in the middle of a sealed segment, and that an enrolled recorder never writes plain audio. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "mf_hpke.h"
#include "mf_seal.h"
#include "mf_sec.h"
#include "mf_store.h"
#include "rig.h"
#include "simcard.h"

#define DEV "dk2-0001"
#define PKT 80u

typedef struct {
    simcard_t card;
    mf_store_t st;
    mf_store_cfg_t cfg;
    tb_t tb;
    ramkv_t kv;
    mf_sec_t sec;
    uint8_t srv_sk[32], srv_pk[65], view_sk[32], view_pk[65];
} rig_t;

static rig_t R;

static void make(bool enrolled, bool viewer)
{
    memset(&R, 0, sizeof(R));
    sim_init(&R.card, 16384);
    R.cfg = (mf_store_cfg_t){.memo_bytes = 64 * 1024, .slot_bytes = 16 * 1024};
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
    tb_init(&R.tb);
    ramkv_init(&R.kv);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(R.srv_sk, R.srv_pk));
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(R.view_sk, R.view_pk));
    mf_sec_init(&R.sec, tb_crypto(&R.tb), &R.kv.kv, DEV);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
    if (enrolled) {
        TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, R.srv_pk, viewer ? R.view_pk : NULL));
    }
    mf_store_set_sec(&R.st, &R.sec);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&R.st));
}

void setUp(void) {}
void tearDown(void)
{
    sim_free(&R.card);
    tb_free(&R.tb);
}

static void pkt(uint8_t *b, uint32_t rec, uint32_t i)
{
    for (uint32_t k = 0; k < PKT; k++) {
        b[k] = (uint8_t)(rec * 31 + i * 7 + k * 3 + 1);
    }
}

static mf_stamp_t at(uint64_t ms)
{
    return (mf_stamp_t){.clock_ms = 1700000000000ull + ms, .mono_ms = ms};
}

static int begin(uint8_t lane, uint32_t rec, uint32_t seq)
{
    mf_seg_t g = {.rec = rec, .seq = seq, .klass = lane == MF_LANE_MEMO ? MF_CLASS_INSTRUCTION : MF_CLASS_NORMAL, .start = at(0)};

    return mf_store_begin(&R.st, lane, &g);
}

static void put_packets(uint8_t lane, uint32_t rec, uint32_t from, uint32_t n)
{
    uint8_t b[PKT];

    for (uint32_t i = from; i < from + n; i++) {
        pkt(b, rec, i);
        TEST_ASSERT_EQUAL_INT(0, mf_store_append(&R.st, lane, b, PKT));
    }
}

/* Read a closed or recovered segment back as the relay does, and split it into the store's records. */
typedef struct {
    uint8_t *bytes;
    uint32_t len;
    uint8_t *rec[400];
    uint16_t rec_len[400];
    int n;
} seg_bytes_t;

static void read_segment(uint32_t rec, uint32_t seq, seg_bytes_t *out, mf_seg_t *g)
{
    uint32_t pos = 0;

    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, rec, seq, g));
    out->len = g->length_bytes;
    out->bytes = malloc(out->len);
    TEST_ASSERT_EQUAL_INT((int)out->len, mf_store_read(&R.st, rec, seq, 0, out->bytes, out->len));
    out->n = 0;
    while (pos + 4 <= out->len) {
        uint16_t n = (uint16_t)(out->bytes[pos] | (out->bytes[pos + 1] << 8));

        TEST_ASSERT_LESS_OR_EQUAL_UINT32(out->len, pos + 4u + n);
        out->rec[out->n] = out->bytes + pos + 4;
        out->rec_len[out->n++] = n;
        pos += 4u + n;
    }
    TEST_ASSERT_EQUAL_UINT32(out->len, pos);
}

static void ids_of(uint32_t rec, uint32_t seq, uint8_t *ids, size_t *n)
{
    size_t len = strlen(DEV);

    ids[0] = (uint8_t)len;
    memcpy(ids + 1, DEV, len);
    for (int i = 0; i < 4; i++) {
        ids[1 + len + i] = (uint8_t)(rec >> (24 - 8 * i));
        ids[5 + len + i] = (uint8_t)(seq >> (24 - 8 * i));
    }
    *n = len + 9;
}

/* Open every block of a sealed segment as `role`, and compare the packets with those written (rec, i from 0). Returns the number of packets. */
static int open_and_compare(const seg_bytes_t *s, uint32_t rec, uint32_t seq, char role, bool *last)
{
    uint8_t kseg[16], kmac[32], ids[32], want[PKT];
    size_t ids_n, at_ = 0;
    int got = 0;
    static s10_block_t blk;

    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, role, role == 'S' ? R.srv_sk : R.view_sk, role == 'S' ? R.srv_pk : R.view_pk, R.sec.dev_pub, s->rec[0],
                                             s->rec_len[0], kseg, kmac));
    ids_of(rec, seq, ids, &ids_n);
    *last = false;
    for (int b = 1; b < s->n; b++) {
        TEST_ASSERT_EQUAL_INT(0, s10_open_block(&R.tb, ids, ids_n, kseg, role == 'S' ? kmac : NULL, s->rec[b], s->rec_len[b], &blk));
        TEST_ASSERT_EQUAL_UINT32((uint32_t)(b - 1), blk.idx);
        *last = blk.last;
        at_ = 0;
        for (int k = 0; k < blk.npk; k++) {
            size_t len = ((size_t)blk.pt[at_] << 8) | blk.pt[at_ + 1];

            TEST_ASSERT_EQUAL_UINT(PKT, len);
            pkt(want, rec, (uint32_t)got);
            TEST_ASSERT_EQUAL_MEMORY(want, blk.pt + at_ + 2, PKT);
            at_ += 2 + len;
            got++;
        }
    }
    return got;
}

/* Does any sector of the card hold `needle`? */
static bool card_holds(const uint8_t *needle, size_t n)
{
    static uint8_t buf[MF_SECTOR * 2];
    uint64_t sectors = R.card.hw.sector_count(R.card.hw.ctx);

    for (uint64_t s = 0; s + 1 < sectors; s++) {
        R.card.hw.read(R.card.hw.ctx, s, buf, 2);               /* two sectors, so a packet that straddles a boundary is found */
        for (size_t i = 0; i + n <= sizeof(buf); i++) {
            if (buf[i] == needle[0] && memcmp(buf + i, needle, n) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* ---------------------------------------------------------------- the ring */

static void test_a_sealed_segment_reads_back_for_the_server_and_for_the_phone(void)
{
    seg_bytes_t s;
    mf_seg_t g;
    bool last;

    make(true, true);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 0));
    put_packets(MF_LANE_AMBIENT, 4, 0, 120);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    read_segment(4, 0, &s, &g);
    TEST_ASSERT_TRUE(g.flags & MF_SEGF_SEALED);
    TEST_ASSERT_EQUAL_UINT32(120, g.packets);
    TEST_ASSERT_EQUAL_UINT32(120 * MF_PACKET_MS, g.length_ms);                 /* 2.4 s of audio, as the sum of the packets, not of the blocks */
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&R.st, 4, 0));                    /* the segment's hash is of the stored bytes: the server's check is unchanged */
    TEST_ASSERT_EQUAL_INT(120, open_and_compare(&s, 4, 0, 'S', &last));
    TEST_ASSERT_TRUE(last);
    TEST_ASSERT_EQUAL_INT(120, open_and_compare(&s, 4, 0, 'V', &last));
    TEST_ASSERT_TRUE(last);
    free(s.bytes);
}

/* P5: when the server confirms a segment, the wrapped keys of its header are erased. No key of the server or of an old phone opens what is on the card then. */
static void test_a_confirmed_segment_has_no_wrapped_keys_left_and_a_sent_one_still_has(void)
{
    seg_bytes_t s, after;
    mf_seg_t g;
    bool last;
    uint8_t kseg[16], kmac[32];

    make(true, true);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 0));
    put_packets(MF_LANE_AMBIENT, 4, 0, 60);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 4, 0, MF_SEG_SENT));
    read_segment(4, 0, &s, &g);
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.sec.dev_pub, s.rec[0], s.rec_len[0], kseg, kmac));   /* sent: the keys are still there */
    TEST_ASSERT_EQUAL_INT(0, mf_store_set_state(&R.st, 4, 0, MF_SEG_CONFIRMED));
    read_segment(4, 0, &after, &g);
    TEST_ASSERT_EQUAL_UINT32(s.len, after.len);                                   /* the framing and the length do not change */
    TEST_ASSERT_EQUAL_UINT16(s.rec_len[0], after.rec_len[0]);
    TEST_ASSERT_NOT_EQUAL(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.sec.dev_pub, after.rec[0], after.rec_len[0], kseg, kmac));
    TEST_ASSERT_NOT_EQUAL(0, s10_open_header(&R.tb, 'V', R.view_sk, R.view_pk, R.sec.dev_pub, after.rec[0], after.rec_len[0], kseg, kmac));
    TEST_ASSERT_EQUAL_UINT8(0, after.rec[0][after.rec_len[0] - 1]);               /* the end of the header is zero */
    TEST_ASSERT_EQUAL_MEMORY(s.rec[0], after.rec[0], 28 + strlen(DEV));           /* the context is kept */
    TEST_ASSERT_EQUAL_MEMORY(s.rec[1], after.rec[1], s.rec_len[1]);               /* the audio blocks are untouched */
    (void)last;
    free(s.bytes);
    free(after.bytes);
}

static void test_the_bytes_over_the_air_cost_about_one_percent_more_than_plain_audio(void)
{
    seg_bytes_t s;
    mf_seg_t g_sealed, g_plain;
    uint32_t plain_bytes, sealed_bytes;

    make(true, true);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 1, 0));
    put_packets(MF_LANE_AMBIENT, 1, 0, 3000);                                   /* 60 s */
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    read_segment(1, 0, &s, &g_sealed);
    free(s.bytes);
    sealed_bytes = g_sealed.length_bytes;
    mf_store_set_sec(&R.st, NULL);                                              /* the same audio with no keys: the old way */
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 2, 0));
    put_packets(MF_LANE_AMBIENT, 2, 0, 3000);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 2, 0, &g_plain));
    TEST_ASSERT_FALSE(g_plain.flags & MF_SEGF_SEALED);
    plain_bytes = g_plain.length_bytes;
    /* 80 byte packets, so about 11 to a block. The 4 byte header per packet is gone and a block has its own. */
    printf("\n  60 s of 80 byte packets: plain %u bytes, sealed %u bytes (%+.2f%%)\n", plain_bytes, sealed_bytes,
           100.0 * ((double)sealed_bytes - (double)plain_bytes) / (double)plain_bytes);
    TEST_ASSERT_LESS_THAN_UINT32(plain_bytes + plain_bytes / 33, sealed_bytes);          /* under 3% */
}

static void test_the_card_holds_no_packet_of_a_sealed_segment_and_does_of_a_plain_one(void)
{
    uint8_t b[PKT];

    make(true, true);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 0));
    put_packets(MF_LANE_AMBIENT, 4, 0, 200);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    for (uint32_t i = 0; i < 200; i += 17) {
        pkt(b, 4, i);
        TEST_ASSERT_FALSE_MESSAGE(card_holds(b, 32), "a plain piece of an Opus packet is on the card");
    }
    /* the control: the search does find audio that is not sealed */
    mf_store_set_sec(&R.st, NULL);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 5, 0));
    put_packets(MF_LANE_AMBIENT, 5, 0, 20);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    pkt(b, 5, 3);
    TEST_ASSERT_TRUE(card_holds(b, 32));
}

static void test_both_lanes_seal_at_once_with_keys_of_their_own(void)
{
    seg_bytes_t a, m;
    mf_seg_t ga, gm;
    uint8_t kseg_a[16], kseg_m[16], kmac[32];
    bool last;

    make(true, true);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 0));
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_MEMO, 5, 0));
    for (uint32_t i = 0; i < 60; i++) {
        put_packets(MF_LANE_AMBIENT, 4, i, 1);
        put_packets(MF_LANE_MEMO, 5, i, 1);
    }
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_MEMO, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    read_segment(4, 0, &a, &ga);
    read_segment(5, 0, &m, &gm);
    TEST_ASSERT_EQUAL_INT(60, open_and_compare(&a, 4, 0, 'S', &last));
    TEST_ASSERT_EQUAL_INT(60, open_and_compare(&m, 5, 0, 'S', &last));
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.sec.dev_pub, a.rec[0], a.rec_len[0], kseg_a, kmac));
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.sec.dev_pub, m.rec[0], m.rec_len[0], kseg_m, kmac));
    TEST_ASSERT_NOT_EQUAL(0, memcmp(kseg_a, kseg_m, 16));                       /* one key for each segment */
    free(a.bytes);
    free(m.bytes);
}

/* ---------------------------------------------------------------- what the recorder must not do */

static void test_an_enrolled_recorder_never_writes_plain_audio(void)
{
    make(true, false);
    R.sec.dev_ok = false;                                                       /* the device key is not there */
    TEST_ASSERT_EQUAL_INT(-ENOTSUP, begin(MF_LANE_AMBIENT, 4, 0));
    TEST_ASSERT_EQUAL_INT(-ENOTSUP, begin(MF_LANE_MEMO, 5, 0));
    R.sec.dev_ok = true;
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 1));                    /* it recovers when the key is back */
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
}

static void test_a_recorder_that_is_not_enrolled_writes_plain_packets_as_before(void)
{
    mf_seg_t g;
    uint8_t b[PKT], back[PKT];

    make(false, false);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 0));
    put_packets(MF_LANE_AMBIENT, 4, 0, 5);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 4, 0, &g));
    TEST_ASSERT_FALSE(g.flags & MF_SEGF_SEALED);
    TEST_ASSERT_EQUAL_UINT32(5 * (PKT + MF_PACKET_HEADER), g.length_bytes);
    pkt(b, 4, 0);
    TEST_ASSERT_EQUAL_INT(PKT, mf_store_read(&R.st, 4, 0, MF_PACKET_HEADER, back, PKT));
    TEST_ASSERT_EQUAL_MEMORY(b, back, PKT);
}

static void test_a_segment_open_before_enrollment_stays_plain_and_the_next_one_is_sealed(void)
{
    mf_seg_t g;

    make(false, false);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 0));
    put_packets(MF_LANE_AMBIENT, 4, 0, 5);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, R.srv_pk, NULL));      /* the owner enrolls during a recording */
    put_packets(MF_LANE_AMBIENT, 4, 5, 5);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 4, 0, &g));
    TEST_ASSERT_FALSE(g.flags & MF_SEGF_SEALED);
    TEST_ASSERT_EQUAL_UINT32(10, g.packets);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 1));
    put_packets(MF_LANE_AMBIENT, 4, 0, 5);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&R.st, MF_LANE_AMBIENT, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&R.st, 4, 1, &g));
    TEST_ASSERT_TRUE(g.flags & MF_SEGF_SEALED);
}

static void test_a_discarded_sealed_segment_leaves_no_keys_and_no_audio_to_find(void)
{
    uint8_t b[PKT];

    make(true, true);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_MEMO, 5, 0));
    put_packets(MF_LANE_MEMO, 5, 0, 30);
    TEST_ASSERT_EQUAL_INT(0, mf_store_discard(&R.st, MF_LANE_MEMO));
    TEST_ASSERT_FALSE(R.st.lane[MF_LANE_MEMO].sealed);
    TEST_ASSERT_FALSE(R.st.lane[MF_LANE_MEMO].seal.active);
    pkt(b, 5, 2);
    TEST_ASSERT_FALSE(card_holds(b, 32));
}

/* ---------------------------------------------------------------- a power loss */

static void test_a_power_loss_in_a_sealed_segment_keeps_every_whole_block_and_it_still_opens(void)
{
    seg_bytes_t s;
    mf_seg_t g;
    bool last;
    int got;

    make(true, true);
    TEST_ASSERT_EQUAL_INT(0, begin(MF_LANE_AMBIENT, 4, 0));
    put_packets(MF_LANE_AMBIENT, 4, 0, 100);
    TEST_ASSERT_EQUAL_INT(0, mf_store_sync(&R.st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_sync(&R.st));                              /* the cursor that claims the bytes becomes durable at the next sync */
    put_packets(MF_LANE_AMBIENT, 4, 100, 3);                                    /* a few more, unsynced and in the block that is still being filled */
    sim_power_cut(&R.card, CUT_LOSE_ALL, 1);
    sim_power_on(&R.card);
    mf_store_init(&R.st, &R.card.hw, DEV, &R.cfg);
    mf_store_set_sec(&R.st, &R.sec);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&R.st));
    read_segment(4, 0, &s, &g);
    TEST_ASSERT_TRUE(g.flags & MF_SEGF_RECOVERED);
    TEST_ASSERT_TRUE(g.flags & MF_SEGF_SEALED);
    got = open_and_compare(&s, 4, 0, 'S', &last);
    TEST_ASSERT_FALSE_MESSAGE(last, "a segment cut by a power loss has no final block, and says so");
    TEST_ASSERT_GREATER_THAN_INT(60, got);                                      /* the whole blocks written before the cut: all but at most the last few */
    TEST_ASSERT_LESS_OR_EQUAL_INT(100, got);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)got, g.packets);                         /* the recovery counted the packets from the block heads */
    free(s.bytes);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_sealed_segment_reads_back_for_the_server_and_for_the_phone);
    RUN_TEST(test_a_confirmed_segment_has_no_wrapped_keys_left_and_a_sent_one_still_has);
    RUN_TEST(test_the_bytes_over_the_air_cost_about_one_percent_more_than_plain_audio);
    RUN_TEST(test_the_card_holds_no_packet_of_a_sealed_segment_and_does_of_a_plain_one);
    RUN_TEST(test_both_lanes_seal_at_once_with_keys_of_their_own);
    RUN_TEST(test_an_enrolled_recorder_never_writes_plain_audio);
    RUN_TEST(test_a_recorder_that_is_not_enrolled_writes_plain_packets_as_before);
    RUN_TEST(test_a_segment_open_before_enrollment_stays_plain_and_the_next_one_is_sealed);
    RUN_TEST(test_a_discarded_sealed_segment_leaves_no_keys_and_no_audio_to_find);
    RUN_TEST(test_a_power_loss_in_a_sealed_segment_keeps_every_whole_block_and_it_still_opens);
    return UNITY_END();
}
