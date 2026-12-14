/* HMAC, HKDF and HPKE Auth mode against the published vectors (RFC 4231 case 1, RFC 5869 case 1, RFC 9180 appendix A.3.3). */
#include <string.h>

#include "mf_b64u.h"
#include "mf_hpke.h"
#include "tb_crypto.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_hmac_rfc4231_case1(void)
{
    uint8_t key[20], out[32], want[32];

    memset(key, 0x0b, sizeof(key));
    mf_hmac_sha256(key, sizeof(key), (const uint8_t *)"Hi There", 8, out);
    tb_hex("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", want, sizeof(want));
    TEST_ASSERT_EQUAL_MEMORY(want, out, 32);
}

static void test_hmac_with_a_key_longer_than_a_block(void)
{
    /* RFC 4231 case 6: a 131 byte key of 0xaa */
    uint8_t key[131], out[32], want[32];
    const char *msg = "Test Using Larger Than Block-Size Key - Hash Key First";

    memset(key, 0xaa, sizeof(key));
    mf_hmac_sha256(key, sizeof(key), (const uint8_t *)msg, strlen(msg), out);
    tb_hex("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", want, sizeof(want));
    TEST_ASSERT_EQUAL_MEMORY(want, out, 32);
}

static void test_hkdf_rfc5869_case1(void)
{
    uint8_t ikm[22], salt[13], info[10], prk[32], okm[42], want_prk[32], want_okm[42];

    memset(ikm, 0x0b, sizeof(ikm));
    tb_hex("000102030405060708090a0b0c", salt, sizeof(salt));
    tb_hex("f0f1f2f3f4f5f6f7f8f9", info, sizeof(info));
    mf_hkdf_extract(salt, sizeof(salt), ikm, sizeof(ikm), prk);
    tb_hex("077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5", want_prk, sizeof(want_prk));
    TEST_ASSERT_EQUAL_MEMORY(want_prk, prk, 32);
    TEST_ASSERT_EQUAL_INT(0, mf_hkdf_expand(prk, info, sizeof(info), okm, sizeof(okm)));
    tb_hex("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865", want_okm, sizeof(want_okm));
    TEST_ASSERT_EQUAL_MEMORY(want_okm, okm, 42);
    TEST_ASSERT_EQUAL_INT(-22, mf_hkdf_expand(prk, info, sizeof(info), okm, 255 * 32 + 1));
}

/* RFC 9180 A.3.3: DHKEM(P-256, HKDF-SHA256), HKDF-SHA256, AES-128-GCM, mode auth. The recorder is the sender (skSm), the recipient is skRm, the
 * ephemeral key is skEm. */
static void test_hpke_auth_mode_matches_rfc9180_a33(void)
{
    uint8_t sk_e[32], sk_s[32], sk_r[32], pk_s[65], pk_r[65], pk_e[65], info[32], pt[64], aad[16], want_ct[64];
    uint8_t shared[32], want_shared[32], key[16], want_key[16], nonce[12], want_nonce[12];
    uint8_t enc[65], ct[64 + 16], dh1[32], dh2[32];
    size_t info_n, pt_n, aad_n, ct_n;
    tb_t t;
    mf_key_t ks, kr, ke;
    uint8_t scratch[65];

    tb_init(&t);
    tb_hex("6b8de0873aed0c1b2d09b8c7ed54cbf24fdf1dfc7a47fa501f918810642d7b91", sk_e, 32);
    tb_hex("1120ac99fb1fccc1e8230502d245719d1b217fe20505c7648795139d177f0de9", sk_s, 32);
    tb_hex("d929ab4be2e59f6954d6bedd93e638f02d4046cef21115b00cdda2acb2a4440e", sk_r, 32);
    tb_hex("04a817a0902bf28e036d66add5d544cc3a0457eab150f104285df1e293b5c10eef8651213e43d9cd9086c80b309df22cf37609f58c1127f7607e85f210b2804f73", pk_s, 65);
    tb_hex("04423e363e1cd54ce7b7573110ac121399acbc9ed815fae03b72ffbd4c18b01836835c5a09513f28fc971b7266cfde2e96afe84bb0f266920e82c4f53b36e1a78d", pk_r, 65);
    tb_hex("042224f3ea800f7ec55c03f29fc9865f6ee27004f818fcbdc6dc68932c1e52e15b79e264a98f2c535ef06745f3d308624414153b22c7332bc1e691cb4af4d53454", pk_e, 65);
    info_n = tb_hex("4f6465206f6e2061204772656369616e2055726e", info, sizeof(info));
    pt_n = tb_hex("4265617574792069732074727574682c20747275746820626561757479", pt, sizeof(pt));
    aad_n = tb_hex("436f756e742d30", aad, sizeof(aad));
    ct_n = tb_hex("82ffc8c44760db691a07c5627e5fc2c08e7a86979ee79b494a17cc3405446ac2bdb8f265db4a099ed3289ffe19", want_ct, sizeof(want_ct));
    tb_hex("d4aea336439aadf68f9348880aa358086f1480e7c167b6ef15453ba69b94b44f", want_shared, 32);
    tb_hex("19aa8472b3fdc530392b0e54ca17c0f5", want_key, 16);
    tb_hex("b390052d26b67a5b8a8fcaa4", want_nonce, 12);

    /* the pieces, one by one */
    TEST_ASSERT_EQUAL_INT(0, tb_import(&t, sk_s, &ks, scratch));
    TEST_ASSERT_EQUAL_MEMORY(pk_s, scratch, 65);
    TEST_ASSERT_EQUAL_INT(0, tb_import(&t, sk_r, &kr, scratch));
    TEST_ASSERT_EQUAL_MEMORY(pk_r, scratch, 65);
    TEST_ASSERT_EQUAL_INT(0, tb_import(&t, sk_e, &ke, scratch));
    TEST_ASSERT_EQUAL_MEMORY(pk_e, scratch, 65);
    TEST_ASSERT_EQUAL_INT(0, tb_crypto(&t)->ecdh(&t, ke, pk_r, dh1));
    TEST_ASSERT_EQUAL_INT(0, tb_crypto(&t)->ecdh(&t, ks, pk_r, dh2));
    TEST_ASSERT_EQUAL_INT(0, mf_hpke_kem_shared(dh1, dh2, pk_e, pk_r, pk_s, shared));
    TEST_ASSERT_EQUAL_MEMORY(want_shared, shared, 32);
    TEST_ASSERT_EQUAL_INT(0, mf_hpke_key_schedule(shared, info, info_n, key, nonce));
    TEST_ASSERT_EQUAL_MEMORY(want_key, key, 16);
    TEST_ASSERT_EQUAL_MEMORY(want_nonce, nonce, 12);

    /* the whole seal, with the ephemeral key scripted */
    tb_script_ephemeral(&t, sk_e);
    TEST_ASSERT_EQUAL_INT(0, mf_hpke_seal_auth(tb_crypto(&t), ks, pk_s, pk_r, info, info_n, aad, aad_n, pt, pt_n, enc, ct));
    TEST_ASSERT_EQUAL_MEMORY(pk_e, enc, 65);
    TEST_ASSERT_EQUAL_UINT(ct_n, pt_n + 16);
    TEST_ASSERT_EQUAL_MEMORY(want_ct, ct, ct_n);
    tb_free(&t);
}

static void test_a_point_off_the_curve_is_refused(void)
{
    tb_t t;
    mf_key_t k;
    uint8_t pub[65], bad[65], out[32];

    tb_init(&t);
    TEST_ASSERT_EQUAL_INT(0, tb_crypto(&t)->device_key(&t, &k, pub));
    memcpy(bad, pub, 65);
    bad[64] ^= 1;
    TEST_ASSERT_NOT_EQUAL(0, tb_crypto(&t)->ecdh(&t, k, bad, out));
    tb_free(&t);
}

static void test_base64url_round_trips_and_refuses_what_is_not_one_text(void)
{
    uint8_t in[65], back[70];
    char txt[100];

    for (unsigned n = 0; n <= 65; n++) {
        for (unsigned i = 0; i < n; i++) {
            in[i] = (uint8_t)(i * 37 + n);
        }
        TEST_ASSERT_EQUAL_INT((int)MF_B64U_LEN(n), mf_b64u_encode(in, n, txt, sizeof(txt)));
        TEST_ASSERT_EQUAL_INT((int)n, mf_b64u_decode(txt, strlen(txt), back, sizeof(back)));
        if (n) {
            TEST_ASSERT_EQUAL_MEMORY(in, back, n);
        }
    }
    TEST_ASSERT_EQUAL_INT(-1, mf_b64u_decode("AAA=", 4, back, sizeof(back)));        /* no padding */
    TEST_ASSERT_EQUAL_INT(-1, mf_b64u_decode("A+A", 3, back, sizeof(back)));         /* the standard alphabet is not this one */
    TEST_ASSERT_EQUAL_INT(-1, mf_b64u_decode("AAAAA", 5, back, sizeof(back)));       /* one extra character makes no byte count */
    TEST_ASSERT_EQUAL_INT(-1, mf_b64u_decode("AB", 2, back, sizeof(back)));          /* unused bits are not zero: the same value has one text only */
    TEST_ASSERT_EQUAL_INT(-1, mf_b64u_encode(in, 10, txt, 10));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_hmac_rfc4231_case1);
    RUN_TEST(test_hmac_with_a_key_longer_than_a_block);
    RUN_TEST(test_hkdf_rfc5869_case1);
    RUN_TEST(test_hpke_auth_mode_matches_rfc9180_a33);
    RUN_TEST(test_a_point_off_the_curve_is_refused);
    RUN_TEST(test_base64url_round_trips_and_refuses_what_is_not_one_text);
    return UNITY_END();
}
