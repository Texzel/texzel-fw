#include "mf_hpke.h"

#include <errno.h>
#include <string.h>

/* ---------------------------------------------------------------- HMAC and HKDF */

void mf_hmac_init(mf_hmac_t *h, const uint8_t *key, size_t key_len)
{
    uint8_t k[64] = {0};
    uint8_t ipad[64];

    if (key_len > sizeof(k)) {
        mf_sha256_t s;

        mf_sha256_init(&s);
        mf_sha256_update(&s, key, key_len);
        mf_sha256_final(&s, k);
    } else if (key_len) {
        memcpy(k, key, key_len);
    }
    for (size_t i = 0; i < sizeof(k); i++) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36);
        h->opad[i] = (uint8_t)(k[i] ^ 0x5c);
    }
    mf_sha256_init(&h->inner);
    mf_sha256_update(&h->inner, ipad, sizeof(ipad));
    memset(k, 0, sizeof(k));
    memset(ipad, 0, sizeof(ipad));
}

void mf_hmac_update(mf_hmac_t *h, const void *data, size_t len)
{
    mf_sha256_update(&h->inner, data, len);
}

void mf_hmac_final(mf_hmac_t *h, uint8_t out[32])
{
    uint8_t d[32];
    mf_sha256_t o;

    mf_sha256_final(&h->inner, d);
    mf_sha256_init(&o);
    mf_sha256_update(&o, h->opad, sizeof(h->opad));
    mf_sha256_update(&o, d, sizeof(d));
    mf_sha256_final(&o, out);
    memset(d, 0, sizeof(d));
    memset(h->opad, 0, sizeof(h->opad));
}

void mf_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32])
{
    mf_hmac_t h;

    mf_hmac_init(&h, key, key_len);
    mf_hmac_update(&h, msg, msg_len);
    mf_hmac_final(&h, out);
}

void mf_hkdf_extract(const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len, uint8_t prk[32])
{
    mf_hmac_sha256(salt, salt_len, ikm, ikm_len, prk);      /* an empty salt is a block of zeros, which HMAC pads to anyway */
}

int mf_hkdf_expand(const uint8_t prk[32], const uint8_t *info, size_t info_len, uint8_t *out, size_t len)
{
    uint8_t t[32];
    size_t have = 0;
    uint8_t counter = 1;

    if (len > 255u * 32u) {
        return -EINVAL;
    }
    while (have < len) {
        mf_hmac_t h;
        size_t n = len - have < 32 ? len - have : 32;

        mf_hmac_init(&h, prk, 32);
        if (counter > 1) {
            mf_hmac_update(&h, t, 32);
        }
        mf_hmac_update(&h, info, info_len);
        mf_hmac_update(&h, &counter, 1);
        mf_hmac_final(&h, t);
        memcpy(out + have, t, n);
        have += n;
        counter++;
    }
    memset(t, 0, sizeof(t));
    return 0;
}

/* ---------------------------------------------------------------- HPKE (RFC 9180 sections 4 and 5) */

#define LABEL_MAX 16
#define SUITE_MAX 10

static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* LabeledExtract(salt, label, ikm) = Extract(salt, "HPKE-v1" || suite_id || label || ikm) */
static void labeled_extract(const uint8_t *suite, size_t suite_len, const uint8_t *salt, size_t salt_len, const char *label, const uint8_t *ikm, size_t ikm_len,
                            uint8_t out[32])
{
    uint8_t buf[7 + SUITE_MAX + LABEL_MAX + 64];
    size_t n = 0;

    memcpy(buf, "HPKE-v1", 7);
    n = 7;
    memcpy(buf + n, suite, suite_len);
    n += suite_len;
    memcpy(buf + n, label, strlen(label));
    n += strlen(label);
    if (ikm_len) {
        memcpy(buf + n, ikm, ikm_len);
        n += ikm_len;
    }
    mf_hkdf_extract(salt, salt_len, buf, n, out);
}

/* LabeledExpand(prk, label, info, L) = Expand(prk, I2OSP(L, 2) || "HPKE-v1" || suite_id || label || info, L) */
static int labeled_expand(const uint8_t *suite, size_t suite_len, const uint8_t prk[32], const char *label, const uint8_t *info, size_t info_len, uint8_t *out,
                          size_t len)
{
    uint8_t buf[2 + 7 + SUITE_MAX + LABEL_MAX + 200];
    size_t n = 0;

    if (info_len > 200) {
        return -EINVAL;
    }
    put16(buf, (unsigned)len);
    memcpy(buf + 2, "HPKE-v1", 7);
    n = 9;
    memcpy(buf + n, suite, suite_len);
    n += suite_len;
    memcpy(buf + n, label, strlen(label));
    n += strlen(label);
    if (info_len) {
        memcpy(buf + n, info, info_len);
        n += info_len;
    }
    return mf_hkdf_expand(prk, buf, n, out, len);
}

int mf_hpke_kem_shared(const uint8_t dh1[MF_P256_DH], const uint8_t dh2[MF_P256_DH], const uint8_t enc[MF_P256_PUB], const uint8_t pk_r[MF_P256_PUB],
                       const uint8_t pk_s[MF_P256_PUB], uint8_t shared[MF_HPKE_NSECRET])
{
    static const uint8_t kem_suite[5] = {'K', 'E', 'M', 0x00, 0x10};
    uint8_t dh[2 * MF_P256_DH];
    uint8_t ctx[3 * MF_P256_PUB];
    uint8_t prk[32];
    int rc;

    memcpy(dh, dh1, MF_P256_DH);
    memcpy(dh + MF_P256_DH, dh2, MF_P256_DH);
    memcpy(ctx, enc, MF_P256_PUB);
    memcpy(ctx + MF_P256_PUB, pk_r, MF_P256_PUB);
    memcpy(ctx + 2 * MF_P256_PUB, pk_s, MF_P256_PUB);
    labeled_extract(kem_suite, sizeof(kem_suite), NULL, 0, "eae_prk", dh, sizeof(dh), prk);
    rc = labeled_expand(kem_suite, sizeof(kem_suite), prk, "shared_secret", ctx, sizeof(ctx), shared, MF_HPKE_NSECRET);
    memset(dh, 0, sizeof(dh));
    memset(prk, 0, sizeof(prk));
    return rc;
}

int mf_hpke_key_schedule(const uint8_t shared[MF_HPKE_NSECRET], const uint8_t *info, size_t info_len, uint8_t key[MF_HPKE_NK], uint8_t base_nonce[MF_HPKE_NN])
{
    static const uint8_t suite[10] = {'H', 'P', 'K', 'E', 0x00, 0x10, 0x00, 0x01, 0x00, 0x01};
    uint8_t ksc[1 + 32 + 32];
    uint8_t secret[32];
    int rc;

    ksc[0] = 0x02;                                             /* mode_auth */
    labeled_extract(suite, sizeof(suite), NULL, 0, "psk_id_hash", NULL, 0, ksc + 1);
    labeled_extract(suite, sizeof(suite), NULL, 0, "info_hash", info, info_len, ksc + 33);
    labeled_extract(suite, sizeof(suite), shared, MF_HPKE_NSECRET, "secret", NULL, 0, secret);
    rc = labeled_expand(suite, sizeof(suite), secret, "key", ksc, sizeof(ksc), key, MF_HPKE_NK);
    if (rc == 0) {
        rc = labeled_expand(suite, sizeof(suite), secret, "base_nonce", ksc, sizeof(ksc), base_nonce, MF_HPKE_NN);
    }
    memset(secret, 0, sizeof(secret));
    return rc;
}

int mf_hpke_seal_auth(const mf_crypto_t *c, mf_key_t sk_s, const uint8_t pk_s[MF_P256_PUB], const uint8_t pk_r[MF_P256_PUB], const uint8_t *info,
                      size_t info_len, const uint8_t *aad, size_t aad_len, const uint8_t *pt, size_t pt_len, uint8_t enc[MF_P256_PUB], uint8_t *ct)
{
    mf_key_t eph = 0;
    uint8_t dh1[MF_P256_DH], dh2[MF_P256_DH];
    uint8_t shared[MF_HPKE_NSECRET];
    uint8_t key[MF_HPKE_NK], nonce[MF_HPKE_NN];
    int rc;

    rc = c->key_generate(c->ctx, &eph, enc);
    if (rc != 0) {
        return rc;
    }
    rc = c->ecdh(c->ctx, eph, pk_r, dh1);                      /* DH(skE, pkR) */
    c->key_destroy(c->ctx, eph);                               /* the ephemeral private key is gone before anything is sealed */
    if (rc == 0) {
        rc = c->ecdh(c->ctx, sk_s, pk_r, dh2);                 /* DH(skS, pkR) */
    }
    if (rc == 0) {
        rc = mf_hpke_kem_shared(dh1, dh2, enc, pk_r, pk_s, shared);
    }
    if (rc == 0) {
        rc = mf_hpke_key_schedule(shared, info, info_len, key, nonce);   /* sequence number 0: the nonce is the base nonce */
    }
    if (rc == 0) {
        rc = c->gcm_seal(c->ctx, key, nonce, aad, aad_len, pt, pt_len, ct, ct + pt_len);
    }
    memset(dh1, 0, sizeof(dh1));
    memset(dh2, 0, sizeof(dh2));
    memset(shared, 0, sizeof(shared));
    memset(key, 0, sizeof(key));
    return rc;
}
