/* the segment sealer on its own. The vectors (tests/sec10/vectors.txt, made by the independent Python reference), the round trip for the
 * server and for the paired phone, and what a changed byte, a phone's forgery and a wrong key do. The store's use of it is test_store_seal. */
#include <stdlib.h>
#include <string.h>

#include "mf_hpke.h"
#include "mf_seal.h"
#include "mf_sec.h"
#include "rig.h"

#define DEV "tz-0001"

typedef struct {
    tb_t tb;
    ramkv_t kv;
    mf_sec_t sec;
    uint8_t srv_sk[32], srv_pk[65], view_sk[32], view_pk[65], dev_pk[65];
} rig_t;

static rig_t R;

void setUp(void) {}
void tearDown(void)
{
    tb_free(&R.tb);
}

static void rig(bool viewer)
{
    memset(&R, 0, sizeof(R));
    tb_init(&R.tb);
    ramkv_init(&R.kv);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(R.srv_sk, R.srv_pk));
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(R.view_sk, R.view_pk));
    mf_sec_init(&R.sec, tb_crypto(&R.tb), &R.kv.kv, DEV);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
    memcpy(R.dev_pk, R.sec.dev_pub, 65);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, R.srv_pk, viewer ? R.view_pk : NULL));
}

typedef struct {
    uint8_t hdr[MF_SEAL_HEADER_MAX];
    int hdr_len;
    uint8_t blk[64][MF_SEAL_BLOCK_HEAD + MF_SEAL_BLOCK_PT + MF_SEAL_BLOCK_TAIL];
    int blk_len[64];
    int nblk;
} seg_t;

static seg_t S;

/* Seal `n` packets of the given sizes (size[i % nsize]) into S. */
static void seal_packets(uint32_t rec, uint32_t seq, int n, const int *size, int nsize, uint8_t (*pkt)[1024], mf_seal_t *z)
{
    S.nblk = 0;
    S.hdr_len = mf_seal_begin(z, &R.sec, rec, seq, S.hdr, sizeof(S.hdr));
    TEST_ASSERT_GREATER_THAN_INT(0, S.hdr_len);
    for (int i = 0; i < n; i++) {
        int len = size[i % nsize];
        int r = mf_seal_add(z, &R.sec, pkt[i], (uint16_t)len);

        TEST_ASSERT_GREATER_OR_EQUAL_INT(0, r);
        if (r > 0) {
            memcpy(S.blk[S.nblk], z->out, (size_t)r);
            S.blk_len[S.nblk++] = r;
        }
    }
    {
        int r = mf_seal_finish(z, &R.sec);

        TEST_ASSERT_GREATER_THAN_INT(0, r);
        memcpy(S.blk[S.nblk], z->out, (size_t)r);
        S.blk_len[S.nblk++] = r;
    }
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

static void make_packets(uint8_t (*pkt)[1024], int n)
{
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 1024; k++) {
            pkt[i][k] = (uint8_t)(i * 13 + k * 7 + 1);
        }
    }
}

/* ---------------------------------------------------------------- the vectors */

static void test_the_vectors_of_the_python_reference_are_what_the_recorder_writes(void)
{
    static mf_seal_t z;
    uint8_t dev_sk[32], srv_pk[65], view_pk[65], r48[48], e1[32], e2[32], want[1100];
    uint8_t hdr[MF_SEAL_HEADER_MAX];
    char did[16];
    int n, nrec = vec_int("nrecords");
    uint8_t pkt[1024];

    memset(&R, 0, sizeof(R));
    tb_init(&R.tb);
    ramkv_init(&R.kv);
    vec_hex("dev_sk", dev_sk, 32);
    vec_hex("srv_pk", srv_pk, 65);
    vec_hex("view_pk", view_pk, 65);
    TEST_ASSERT_EQUAL_UINT(48, vec_hex("random48", r48, 48));
    vec_hex("eph_s_sk", e1, 32);
    vec_hex("eph_v_sk", e2, 32);
    memset(did, 0, sizeof(did));
    vec_hex("device_id", (uint8_t *)did, sizeof(did) - 1);
    TEST_ASSERT_EQUAL_STRING(DEV, did);

    tb_set_device_key(&R.tb, dev_sk);
    mf_sec_init(&R.sec, tb_crypto(&R.tb), &R.kv.kv, did);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, srv_pk, view_pk));
    {
        uint8_t dev_pk[65];

        vec_hex("dev_pk", dev_pk, 65);
        TEST_ASSERT_EQUAL_MEMORY(dev_pk, R.sec.dev_pub, 65);
    }

    tb_script_random(&R.tb, r48, 48);
    tb_script_ephemeral(&R.tb, e1);
    tb_script_ephemeral(&R.tb, e2);
    n = mf_seal_begin(&z, &R.sec, (uint32_t)vec_int("rec"), (uint32_t)vec_int("seq"), hdr, sizeof(hdr));
    TEST_ASSERT_EQUAL_UINT((unsigned)n, vec_hex("rec0", want, sizeof(want)));
    TEST_ASSERT_EQUAL_MEMORY(want, hdr, (size_t)n);

    int idx = 1;

    for (int i = 0; i < vec_int("npackets"); i++) {
        char name[16];
        size_t len;
        int r;

        snprintf(name, sizeof(name), "pkt%d", i);
        len = vec_hex(name, pkt, sizeof(pkt));
        r = mf_seal_add(&z, &R.sec, pkt, (uint16_t)len);
        if (r > 0) {
            snprintf(name, sizeof(name), "rec%d", idx++);
            TEST_ASSERT_EQUAL_UINT((unsigned)r, vec_hex(name, want, sizeof(want)));
            TEST_ASSERT_EQUAL_MEMORY(want, z.out, (size_t)r);
        }
    }
    {
        char name[16];
        int r = mf_seal_finish(&z, &R.sec);

        snprintf(name, sizeof(name), "rec%d", idx++);
        TEST_ASSERT_EQUAL_UINT((unsigned)r, vec_hex(name, want, sizeof(want)));
        TEST_ASSERT_EQUAL_MEMORY(want, z.out, (size_t)r);
    }
    TEST_ASSERT_EQUAL_INT(nrec, idx);
}

/* ---------------------------------------------------------------- the round trip */

static void open_all(char role, const uint8_t *sk, const uint8_t *pk, uint32_t rec, uint32_t seq, uint8_t (*pkt)[1024], int n, const int *size, int nsize,
                     bool use_mac)
{
    uint8_t kseg[16], kmac[32], ids[32];
    size_t ids_n, at = 0;
    int got = 0;

    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, role, sk, pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
    ids_of(rec, seq, ids, &ids_n);
    for (int b = 0; b < S.nblk; b++) {
        static s10_block_t blk;

        TEST_ASSERT_EQUAL_INT(0, s10_open_block(&R.tb, ids, ids_n, kseg, use_mac ? kmac : NULL, S.blk[b], (size_t)S.blk_len[b], &blk));
        TEST_ASSERT_EQUAL_UINT32((uint32_t)b, blk.idx);
        TEST_ASSERT_EQUAL(b == S.nblk - 1, blk.last);
        at = 0;
        for (int k = 0; k < blk.npk; k++) {
            size_t len = ((size_t)blk.pt[at] << 8) | blk.pt[at + 1];

            TEST_ASSERT_EQUAL_UINT((unsigned)size[got % nsize], len);
            TEST_ASSERT_EQUAL_MEMORY(pkt[got], blk.pt + at + 2, len);
            at += 2 + len;
            got++;
        }
        TEST_ASSERT_EQUAL_UINT(blk.pt_len, at);
    }
    TEST_ASSERT_EQUAL_INT(n, got);
}

static void test_the_server_and_the_paired_phone_both_open_every_packet(void)
{
    static mf_seal_t z;
    static uint8_t pkt[200][1024];
    const int size[] = {80, 83, 77, 160, 92};
    int n = 200;

    rig(true);
    make_packets(pkt, n);
    seal_packets(12, 5, n, size, 5, pkt, &z);
    TEST_ASSERT_GREATER_THAN_INT(3, S.nblk);
    for (int b = 0; b < S.nblk; b++) {
        TEST_ASSERT_LESS_OR_EQUAL_INT(1020, S.blk_len[b]);          /* with the store's 4 byte header it fits MF_MAX_PACKET */
    }
    open_all('S', R.srv_sk, R.srv_pk, 12, 5, pkt, n, size, 5, true);
    open_all('V', R.view_sk, R.view_pk, 12, 5, pkt, n, size, 5, false);
}

static void test_no_phone_no_wrap_for_it(void)
{
    static mf_seal_t z;
    static uint8_t pkt[4][1024];
    const int size[] = {80};
    uint8_t kseg[16], kmac[32];

    rig(false);
    make_packets(pkt, 4);
    seal_packets(1, 1, 4, size, 1, pkt, &z);
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
    TEST_ASSERT_EQUAL_INT(-ENOENT, s10_open_header(&R.tb, 'V', R.view_sk, R.view_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
}

static void test_the_phones_key_does_not_open_the_server_wrap_and_gets_no_mac_key(void)
{
    static mf_seal_t z;
    static uint8_t pkt[4][1024];
    const int size[] = {80};
    uint8_t kseg[16], kmac[32];

    rig(true);
    make_packets(pkt, 4);
    seal_packets(1, 1, 4, size, 1, pkt, &z);
    TEST_ASSERT_NOT_EQUAL(0, s10_open_header(&R.tb, 'S', R.view_sk, R.view_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
    /* the phone's wrap holds Kseg alone: sixteen bytes and a tag, no more */
    {
        size_t ctx = 8 + strlen(DEV) + 8 + 12, wrap_s = 65 + 48 + 16, wrap_v = 65 + 16 + 16;

        TEST_ASSERT_EQUAL_UINT(ctx + wrap_s + wrap_v, (size_t)S.hdr_len);
    }
}

/* ---------------------------------------------------------------- what an attacker can do */

static void test_one_changed_bit_anywhere_in_a_block_is_refused_by_the_server(void)
{
    static mf_seal_t z;
    static uint8_t pkt[40][1024];
    const int size[] = {80};
    uint8_t kseg[16], kmac[32], ids[32];
    size_t ids_n;
    static s10_block_t blk;

    rig(true);
    make_packets(pkt, 40);
    seal_packets(3, 9, 40, size, 1, pkt, &z);
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
    ids_of(3, 9, ids, &ids_n);
    for (int b = 0; b < S.nblk; b++) {
        for (int i = 0; i < S.blk_len[b]; i++) {
            S.blk[b][i] ^= 0x01;
            TEST_ASSERT_NOT_EQUAL_MESSAGE(0, s10_open_block(&R.tb, ids, ids_n, kseg, kmac, S.blk[b], (size_t)S.blk_len[b], &blk), "a changed byte was accepted");
            S.blk[b][i] ^= 0x01;
        }
        TEST_ASSERT_EQUAL_INT(0, s10_open_block(&R.tb, ids, ids_n, kseg, kmac, S.blk[b], (size_t)S.blk_len[b], &blk));
    }
}

static void test_a_block_moved_to_another_segment_is_refused(void)
{
    static mf_seal_t z;
    static uint8_t pkt[10][1024];
    const int size[] = {80};
    uint8_t kseg[16], kmac[32], ids[32];
    size_t ids_n;
    static s10_block_t blk;

    rig(true);
    make_packets(pkt, 10);
    seal_packets(3, 9, 10, size, 1, pkt, &z);
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
    ids_of(3, 10, ids, &ids_n);                                   /* the same keys, claimed as segment 10 */
    TEST_ASSERT_NOT_EQUAL(0, s10_open_block(&R.tb, ids, ids_n, kseg, kmac, S.blk[0], (size_t)S.blk_len[0], &blk));
}

static void test_a_header_with_another_segment_number_does_not_open(void)
{
    static mf_seal_t z;
    static uint8_t pkt[4][1024];
    const int size[] = {80};
    uint8_t kseg[16], kmac[32];

    rig(true);
    make_packets(pkt, 4);
    seal_packets(3, 9, 4, size, 1, pkt, &z);
    S.hdr[8 + strlen(DEV) + 3] ^= 1;                              /* rec, inside the AAD of both wraps */
    TEST_ASSERT_NOT_EQUAL(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
    TEST_ASSERT_NOT_EQUAL(0, s10_open_header(&R.tb, 'V', R.view_sk, R.view_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
}

static void test_a_wrap_made_by_another_device_key_is_refused(void)
{
    static mf_seal_t z;
    static uint8_t pkt[4][1024];
    const int size[] = {80};
    uint8_t kseg[16], kmac[32], other_sk[32], other_pk[65];

    rig(true);
    make_packets(pkt, 4);
    seal_packets(3, 9, 4, size, 1, pkt, &z);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(other_sk, other_pk));
    /* the server believes this segment came from another recorder: Auth mode fails, the wrap does not open */
    TEST_ASSERT_NOT_EQUAL(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, other_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
}

static void test_a_block_the_phone_makes_with_its_key_passes_the_gcm_tag_but_not_the_mac(void)
{
    static mf_seal_t z;
    static uint8_t pkt[10][1024];
    const int size[] = {80};
    uint8_t kseg[16], kmac[32], ids[32], head[5], nonce[12] = {0}, aad[40], forged[200], pt[3] = {0, 1, 'x'};
    size_t ids_n;
    static s10_block_t blk;

    rig(true);
    make_packets(pkt, 10);
    seal_packets(3, 9, 10, size, 1, pkt, &z);
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'V', R.view_sk, R.view_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, NULL));   /* all the phone gets */
    TEST_ASSERT_EQUAL_INT(0, s10_open_header(&R.tb, 'S', R.srv_sk, R.srv_pk, R.dev_pk, S.hdr, (size_t)S.hdr_len, kseg, kmac));
    ids_of(3, 9, ids, &ids_n);
    memcpy(head, S.blk[0], 5);
    head[4] = 1;
    memcpy(aad, ids, ids_n);
    memcpy(aad + ids_n, head, 5);
    memcpy(forged, head, 5);
    TEST_ASSERT_EQUAL_INT(0, tb_crypto(&R.tb)->gcm_seal(&R.tb, kseg, nonce, aad, ids_n + 5, pt, 3, forged + 5, forged + 8));
    memset(forged + 8 + 16, 0, 16);                                /* the phone cannot compute the MAC: it has no Kmac */
    TEST_ASSERT_EQUAL_INT(0, s10_open_block(&R.tb, ids, ids_n, kseg, NULL, forged, 8 + 16 + 16, &blk));          /* the phone's own check is content */
    TEST_ASSERT_NOT_EQUAL(0, s10_open_block(&R.tb, ids, ids_n, kseg, kmac, forged, 8 + 16 + 16, &blk));          /* the server's is not */
}

/* ---------------------------------------------------------------- the writer's own rules */

static void test_nothing_is_sealed_before_enrollment_and_nothing_oversized_is_taken(void)
{
    static mf_seal_t z;
    uint8_t hdr[MF_SEAL_HEADER_MAX], pkt[1024] = {0};

    memset(&R, 0, sizeof(R));
    tb_init(&R.tb);
    ramkv_init(&R.kv);
    mf_sec_init(&R.sec, tb_crypto(&R.tb), &R.kv.kv, DEV);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
    TEST_ASSERT_FALSE(mf_sec_sealing(&R.sec));
    TEST_ASSERT_EQUAL_INT(-ENOTSUP, mf_seal_begin(&z, &R.sec, 1, 1, hdr, sizeof(hdr)));
    TEST_ASSERT_EQUAL_INT(-EINVAL, mf_seal_add(&z, &R.sec, pkt, 80));         /* no segment is open */

    tb_free(&R.tb);
    rig(false);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_seal_begin(&z, &R.sec, 1, 1, hdr, sizeof(hdr)));
    TEST_ASSERT_EQUAL_INT(-EMSGSIZE, mf_seal_add(&z, &R.sec, pkt, 0));
    TEST_ASSERT_EQUAL_INT(-EMSGSIZE, mf_seal_add(&z, &R.sec, pkt, MF_SEAL_BLOCK_PT - 1));        /* with its 2 byte length it would not fit an empty block */
    TEST_ASSERT_EQUAL_INT(0, mf_seal_add(&z, &R.sec, pkt, MF_SEAL_BLOCK_PT - 2));                 /* it just does */
    TEST_ASSERT_GREATER_THAN_INT(0, mf_seal_add(&z, &R.sec, pkt, 1));                             /* the next packet closes that block */
}

static void test_a_block_never_holds_more_than_255_packets(void)
{
    static mf_seal_t z;
    static uint8_t pkt[1][1024];
    uint8_t hdr[MF_SEAL_HEADER_MAX];
    int closed = 0;

    rig(false);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_seal_begin(&z, &R.sec, 1, 1, hdr, sizeof(hdr)));
    for (int i = 0; i < 256; i++) {
        int r = mf_seal_add(&z, &R.sec, pkt[0], 1);

        if (r > 0) {
            closed = i;
            TEST_ASSERT_EQUAL_UINT8(255, z.out[4]);
        }
    }
    TEST_ASSERT_EQUAL_INT(255, closed);
}

static void test_the_keys_are_gone_when_the_segment_closes(void)
{
    static mf_seal_t z;
    static uint8_t pkt[4][1024];
    const int size[] = {80};
    int live_before = 0, live_after = 0;
    static const uint8_t zero[32];

    rig(true);
    make_packets(pkt, 4);
    for (int i = 0; i < TB_KEYS; i++) {
        live_before += R.tb.keys[i] != NULL;
    }
    seal_packets(3, 9, 4, size, 1, pkt, &z);
    for (int i = 0; i < TB_KEYS; i++) {
        live_after += R.tb.keys[i] != NULL;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(live_before, live_after, "an ephemeral private key is still held after the wrap");
    TEST_ASSERT_EQUAL_MEMORY(zero, z.kseg, 16);
    TEST_ASSERT_EQUAL_MEMORY(zero, z.kmac, 32);
    TEST_ASSERT_FALSE(z.active);
}

static void test_opening_a_segment_costs_two_key_pairs_and_four_agreements(void)
{
    static mf_seal_t z;
    uint8_t hdr[MF_SEAL_HEADER_MAX];
    unsigned long long g0, e0;

    rig(true);
    g0 = R.tb.calls_gen;
    e0 = R.tb.calls_ecdh;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_seal_begin(&z, &R.sec, 1, 1, hdr, sizeof(hdr)));
    TEST_ASSERT_EQUAL_UINT64(2, R.tb.calls_gen - g0);
    TEST_ASSERT_EQUAL_UINT64(4, R.tb.calls_ecdh - e0);
    mf_seal_wipe(&z);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_vectors_of_the_python_reference_are_what_the_recorder_writes);
    RUN_TEST(test_the_server_and_the_paired_phone_both_open_every_packet);
    RUN_TEST(test_no_phone_no_wrap_for_it);
    RUN_TEST(test_the_phones_key_does_not_open_the_server_wrap_and_gets_no_mac_key);
    RUN_TEST(test_one_changed_bit_anywhere_in_a_block_is_refused_by_the_server);
    RUN_TEST(test_a_block_moved_to_another_segment_is_refused);
    RUN_TEST(test_a_header_with_another_segment_number_does_not_open);
    RUN_TEST(test_a_wrap_made_by_another_device_key_is_refused);
    RUN_TEST(test_a_block_the_phone_makes_with_its_key_passes_the_gcm_tag_but_not_the_mac);
    RUN_TEST(test_nothing_is_sealed_before_enrollment_and_nothing_oversized_is_taken);
    RUN_TEST(test_a_block_never_holds_more_than_255_packets);
    RUN_TEST(test_the_keys_are_gone_when_the_segment_closes);
    RUN_TEST(test_opening_a_segment_costs_two_key_pairs_and_four_agreements);
    return UNITY_END();
}
