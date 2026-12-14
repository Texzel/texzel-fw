#include "tb_crypto.h"

#include <errno.h>
#include <string.h>

#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdh.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/rand.h>

#include "mf_hpke.h"
#include "mf_seal.h"

#pragma GCC diagnostic ignored "-Wdeprecated-declarations"      /* the EC_KEY calls are the shortest way to a raw scalar; this is test code */

static EC_GROUP *the_group;

static const EC_GROUP *group(void)
{
    if (!the_group) {
        the_group = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    }
    return the_group;
}

static EC_KEY *key_from_sk(const uint8_t sk[32])
{
    EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
    BIGNUM *d = BN_bin2bn(sk, 32, NULL);
    EC_POINT *p = EC_POINT_new(group());

    if (!k || !d || !p || !EC_POINT_mul(group(), p, d, NULL, NULL, NULL) || !EC_KEY_set_private_key(k, d) || !EC_KEY_set_public_key(k, p)) {
        EC_KEY_free(k);
        k = NULL;
    }
    BN_free(d);
    EC_POINT_free(p);
    return k;
}

static int pub_of(EC_KEY *k, uint8_t pub[MF_P256_PUB])
{
    return EC_POINT_point2oct(group(), EC_KEY_get0_public_key(k), POINT_CONVERSION_UNCOMPRESSED, pub, MF_P256_PUB, NULL) == MF_P256_PUB ? 0 : -EIO;
}

static mf_key_t put_key(tb_t *t, EC_KEY *k)
{
    for (int i = 0; i < TB_KEYS; i++) {
        if (!t->keys[i]) {
            t->keys[i] = k;
            return (mf_key_t)(i + 1);
        }
    }
    EC_KEY_free(k);
    return 0;
}

static int b_random(void *ctx, uint8_t *out, size_t len)
{
    tb_t *t = ctx;
    size_t take = t->rnd_len - t->rnd_pos < len ? t->rnd_len - t->rnd_pos : len;

    memcpy(out, t->rnd + t->rnd_pos, take);
    t->rnd_pos += take;
    return len > take && RAND_bytes(out + take, (int)(len - take)) != 1 ? -EIO : 0;
}

static int b_gen(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB])
{
    tb_t *t = ctx;
    EC_KEY *k;

    t->calls_gen++;
    if (t->eph_pos < t->eph_n) {
        k = key_from_sk(t->eph[t->eph_pos++]);
    } else {
        k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
        if (k && EC_KEY_generate_key(k) != 1) {
            EC_KEY_free(k);
            k = NULL;
        }
    }
    if (!k || pub_of(k, pub) != 0) {
        return -EIO;
    }
    *key = put_key(t, k);
    return *key ? 0 : -ENOMEM;
}

static void b_destroy(void *ctx, mf_key_t key)
{
    tb_t *t = ctx;

    if (key >= 1 && key <= TB_KEYS && t->keys[key - 1]) {
        EC_KEY_free(t->keys[key - 1]);
        t->keys[key - 1] = NULL;
    }
}

static int dh(tb_t *t, EC_KEY *k, const uint8_t peer[MF_P256_PUB], uint8_t out[MF_P256_DH])
{
    EC_POINT *p = EC_POINT_new(group());
    int r;

    (void)t;
    if (!p || EC_POINT_oct2point(group(), p, peer, MF_P256_PUB, NULL) != 1) {          /* checks that the point is on the curve */
        EC_POINT_free(p);
        return -EINVAL;
    }
    r = ECDH_compute_key(out, MF_P256_DH, p, k, NULL);
    EC_POINT_free(p);
    return r == (int)MF_P256_DH ? 0 : -EINVAL;
}

static int b_ecdh(void *ctx, mf_key_t key, const uint8_t peer[MF_P256_PUB], uint8_t out[MF_P256_DH])
{
    tb_t *t = ctx;

    t->calls_ecdh++;
    if (key < 1 || key > TB_KEYS || !t->keys[key - 1]) {
        return -EINVAL;
    }
    return dh(t, t->keys[key - 1], peer, out);
}

static int b_device_key(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB])
{
    tb_t *t = ctx;

    if (!t->have_dev) {
        EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);

        if (!k || EC_KEY_generate_key(k) != 1) {
            return -EIO;
        }
        t->dev = put_key(t, k);
        t->have_dev = true;
    }
    *key = t->dev;
    return pub_of(t->keys[t->dev - 1], pub);
}

static int b_device_key_renew(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB])
{
    tb_t *t = ctx;

    t->have_dev = false;
    t->renews++;
    return b_device_key(ctx, key, pub);
}

static int b_verify(void *ctx, const uint8_t pub[MF_P256_PUB], const uint8_t hash[32], const uint8_t sig[MF_ECDSA_SIG])
{
    tb_t *t = ctx;
    EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
    EC_POINT *p = EC_POINT_new(group());
    ECDSA_SIG *s = ECDSA_SIG_new();
    int r = -EINVAL;

    t->calls_verify++;
    if (k && p && s && EC_POINT_oct2point(group(), p, pub, MF_P256_PUB, NULL) == 1 && EC_KEY_set_public_key(k, p) == 1 &&
        ECDSA_SIG_set0(s, BN_bin2bn(sig, 32, NULL), BN_bin2bn(sig + 32, 32, NULL)) == 1) {
        r = ECDSA_do_verify(hash, 32, s, k) == 1 ? 0 : -EBADMSG;
    }
    ECDSA_SIG_free(s);
    EC_POINT_free(p);
    EC_KEY_free(k);
    return r;
}

static int b_gcm_seal(void *ctx, const uint8_t key[MF_GCM_KEY], const uint8_t nonce[MF_GCM_NONCE], const uint8_t *aad, size_t aad_len, const uint8_t *pt,
                      size_t len, uint8_t *ct, uint8_t tag[MF_GCM_TAG])
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int n = 0, r = -EIO;

    ((tb_t *)ctx)->calls_gcm++;
    if (c && EVP_EncryptInit_ex(c, EVP_aes_128_gcm(), NULL, key, nonce) == 1 && (aad_len == 0 || EVP_EncryptUpdate(c, NULL, &n, aad, (int)aad_len) == 1) &&
        (len == 0 || EVP_EncryptUpdate(c, ct, &n, pt, (int)len) == 1) && EVP_EncryptFinal_ex(c, ct + len, &n) == 1 &&
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, MF_GCM_TAG, tag) == 1) {
        r = 0;
    }
    EVP_CIPHER_CTX_free(c);
    return r;
}

static int b_gcm_open(void *ctx, const uint8_t key[MF_GCM_KEY], const uint8_t nonce[MF_GCM_NONCE], const uint8_t *aad, size_t aad_len, const uint8_t *ct,
                      size_t len, const uint8_t tag[MF_GCM_TAG], uint8_t *pt)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int n = 0, r = -EBADMSG;
    uint8_t tg[MF_GCM_TAG];

    (void)ctx;
    memcpy(tg, tag, sizeof(tg));
    if (c && EVP_DecryptInit_ex(c, EVP_aes_128_gcm(), NULL, key, nonce) == 1 && (aad_len == 0 || EVP_DecryptUpdate(c, NULL, &n, aad, (int)aad_len) == 1) &&
        (len == 0 || EVP_DecryptUpdate(c, pt, &n, ct, (int)len) == 1) && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, MF_GCM_TAG, tg) == 1 &&
        EVP_DecryptFinal_ex(c, pt + len, &n) == 1) {
        r = 0;
    }
    EVP_CIPHER_CTX_free(c);
    return r;
}

size_t tb_hex(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = 0;
    int hi = -1;

    for (; *hex; hex++) {
        int v;

        if (*hex >= '0' && *hex <= '9') {
            v = *hex - '0';
        } else if (*hex >= 'a' && *hex <= 'f') {
            v = *hex - 'a' + 10;
        } else if (*hex >= 'A' && *hex <= 'F') {
            v = *hex - 'A' + 10;
        } else {
            continue;
        }
        if (hi < 0) {
            hi = v;
        } else if (n < cap) {
            out[n++] = (uint8_t)(hi * 16 + v);
            hi = -1;
        }
    }
    return n;
}

void tb_tohex(const uint8_t *in, size_t n, char *out)
{
    static const char H[] = "0123456789abcdef";

    for (size_t i = 0; i < n; i++) {
        out[2 * i] = H[in[i] >> 4];
        out[2 * i + 1] = H[in[i] & 15];
    }
    out[2 * n] = '\0';
}

void tb_init(tb_t *t)
{
    memset(t, 0, sizeof(*t));
    t->cr = (mf_crypto_t){.ctx = t, .random = b_random, .key_generate = b_gen, .key_destroy = b_destroy, .ecdh = b_ecdh, .device_key = b_device_key,
                          .device_key_renew = b_device_key_renew, .ecdsa_verify = b_verify, .gcm_seal = b_gcm_seal, .gcm_open = b_gcm_open};
}

void tb_free(tb_t *t)
{
    for (int i = 0; i < TB_KEYS; i++) {
        if (t->keys[i]) {
            EC_KEY_free(t->keys[i]);
            t->keys[i] = NULL;
        }
    }
    EC_GROUP_free(the_group);                  /* made again by the next test that needs it, so the leak check sees nothing left behind */
    the_group = NULL;
}

const mf_crypto_t *tb_crypto(tb_t *t)
{
    return &t->cr;
}

void tb_script_random(tb_t *t, const uint8_t *bytes, size_t n)
{
    memcpy(t->rnd + t->rnd_len, bytes, n);
    t->rnd_len += n;
}

void tb_script_ephemeral(tb_t *t, const uint8_t sk[32])
{
    memcpy(t->eph[t->eph_n++], sk, 32);
}

void tb_set_device_key(tb_t *t, const uint8_t sk[32])
{
    EC_KEY *k = key_from_sk(sk);

    t->dev = put_key(t, k);
    t->have_dev = true;
    memcpy(t->dev_sk, sk, 32);
}

int tb_import(tb_t *t, const uint8_t sk[32], mf_key_t *key, uint8_t pub[MF_P256_PUB])
{
    EC_KEY *k = key_from_sk(sk);

    if (!k || pub_of(k, pub) != 0) {
        return -EIO;
    }
    *key = put_key(t, k);
    return 0;
}

int tb_new_pair(uint8_t sk[32], uint8_t pub[MF_P256_PUB])
{
    EC_KEY *k = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
    int r = -EIO;

    if (k && EC_KEY_generate_key(k) == 1 && BN_bn2binpad(EC_KEY_get0_private_key(k), sk, 32) == 32) {
        r = pub_of(k, pub);
    }
    EC_KEY_free(k);
    return r;
}

int tb_sign(const uint8_t sk[32], const uint8_t hash[32], uint8_t sig[MF_ECDSA_SIG])
{
    EC_KEY *k = key_from_sk(sk);
    ECDSA_SIG *s = k ? ECDSA_do_sign(hash, 32, k) : NULL;
    const BIGNUM *r, *ss;
    int rc = -EIO;

    if (s) {
        ECDSA_SIG_get0(s, &r, &ss);
        if (BN_bn2binpad(r, sig, 32) == 32 && BN_bn2binpad(ss, sig + 32, 32) == 32) {
            rc = 0;
        }
    }
    ECDSA_SIG_free(s);
    EC_KEY_free(k);
    return rc;
}

/* ---------------------------------------------------------------- the server's side of a sealed segment */

int s10_open_header(tb_t *t, char role, const uint8_t recipient_sk[32], const uint8_t recipient_pub[MF_P256_PUB], const uint8_t dev_pub[MF_P256_PUB],
                    const uint8_t *hdr, size_t hdr_len, uint8_t kseg[16], uint8_t kmac[32])
{
    static const char PREFIX[] = "seg-wrap-v1";
    size_t n, ctx_len, o, plen = role == 'S' ? 48 : 16;
    uint8_t info[sizeof(PREFIX)];
    uint8_t dh1[MF_P256_DH], dh2[MF_P256_DH], shared[32], key[16], nonce[12], pt[48];
    mf_key_t k;
    uint8_t pub[MF_P256_PUB];
    int rc;

    if (hdr_len < 40 || memcmp(hdr, MF_SEAL_MAGIC, 4) != 0 || hdr[4] != MF_SEAL_VERSION || hdr[5] != MF_SEAL_SUITE) {
        return -EBADMSG;
    }
    n = hdr[7];
    ctx_len = 8 + n + 8 + 12;
    o = ctx_len + MF_P256_PUB + 48 + MF_HPKE_TAG;                       /* where the phone's wrap starts, if there is one */
    if (role == 'V') {
        if (!(hdr[6] & MF_SEAL_F_VIEWER)) {
            return -ENOENT;
        }
    } else {
        o = ctx_len;
    }
    if (hdr_len < o + MF_P256_PUB + plen + MF_HPKE_TAG) {
        return -EBADMSG;
    }
    if (tb_import(t, recipient_sk, &k, pub) != 0) {
        return -EIO;
    }
    memcpy(info, PREFIX, sizeof(PREFIX) - 1);
    info[sizeof(PREFIX) - 1] = (uint8_t)role;
    rc = b_ecdh(t, k, hdr + o, dh1);                                      /* DH(skR, pkE) */
    if (rc == 0) {
        rc = b_ecdh(t, k, dev_pub, dh2);                                  /* DH(skR, pkS) */
    }
    b_destroy(t, k);
    if (rc == 0) {
        rc = mf_hpke_kem_shared(dh1, dh2, hdr + o, recipient_pub, dev_pub, shared);
    }
    if (rc == 0) {
        rc = mf_hpke_key_schedule(shared, info, sizeof(info), key, nonce);
    }
    if (rc == 0) {
        rc = b_gcm_open(t, key, nonce, hdr, ctx_len, hdr + o + MF_P256_PUB, plen, hdr + o + MF_P256_PUB + plen, pt);
    }
    if (rc == 0) {
        memcpy(kseg, pt, 16);
        if (role == 'S' && kmac) {
            memcpy(kmac, pt + 16, 32);
        }
    }
    return rc;
}

int s10_open_block(tb_t *t, const uint8_t *ids, size_t ids_len, const uint8_t kseg[16], const uint8_t *kmac, const uint8_t *rec, size_t rec_len,
                   s10_block_t *out)
{
    uint8_t nonce[12] = {0};
    uint8_t aad[64];
    size_t n;
    uint32_t w;

    if (rec_len < MF_SEAL_BLOCK_HEAD + MF_SEAL_BLOCK_TAIL || ids_len + MF_SEAL_BLOCK_HEAD > sizeof(aad)) {
        return -EBADMSG;
    }
    n = rec_len - MF_SEAL_BLOCK_HEAD - MF_SEAL_BLOCK_TAIL;
    w = ((uint32_t)rec[0] << 24) | ((uint32_t)rec[1] << 16) | ((uint32_t)rec[2] << 8) | rec[3];
    out->idx = w & 0x7fffffffu;
    out->last = (w & MF_SEAL_IDX_FINAL) != 0;
    out->npk = rec[4];
    memcpy(nonce + 8, rec, 4);
    nonce[8] &= 0x7f;
    memcpy(aad, ids, ids_len);
    memcpy(aad + ids_len, rec, MF_SEAL_BLOCK_HEAD);
    if (kmac) {
        uint8_t mac[32];
        mf_hmac_t h;
        unsigned diff = 0;

        mf_hmac_init(&h, kmac, 32);
        mf_hmac_update(&h, "TZM1", 4);
        mf_hmac_update(&h, aad, ids_len + MF_SEAL_BLOCK_HEAD);
        mf_hmac_update(&h, rec + MF_SEAL_BLOCK_HEAD, n + MF_GCM_TAG);
        mf_hmac_final(&h, mac);
        for (unsigned i = 0; i < MF_SEAL_MAC_LEN; i++) {
            diff |= (unsigned)(mac[i] ^ rec[MF_SEAL_BLOCK_HEAD + n + MF_GCM_TAG + i]);
        }
        if (diff) {
            return -EBADMSG;
        }
    }
    out->pt_len = n;
    return b_gcm_open(t, kseg, nonce, aad, ids_len + MF_SEAL_BLOCK_HEAD, rec + MF_SEAL_BLOCK_HEAD, n, rec + MF_SEAL_BLOCK_HEAD + n, out->pt);
}
