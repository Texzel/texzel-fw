#include "mf_seal.h"

#include <errno.h>
#include <string.h>

#include "mf_hpke.h"

#define INFO_PREFIX "seg-wrap-v1"
#define MAC_TAG "TZM1"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

void mf_seal_wipe(mf_seal_t *z)
{
    memset(z, 0, sizeof(*z));                  /* keys, plaintext and the last record go together */
}

int mf_seal_begin(mf_seal_t *z, mf_sec_t *sec, uint32_t rec, uint32_t seq, uint8_t *hdr, size_t cap)
{
    const mf_crypto_t *c = sec->cr;
    uint8_t info[sizeof(INFO_PREFIX)];         /* the prefix without its terminator, then the role */
    uint8_t pt[MF_GCM_KEY + 32];
    size_t n = strlen(sec->device_id), o, ctx_len;
    int rc;

    if (!mf_sec_sealing(sec) || n > MF_SEAL_ID_MAX) {
        return -ENOTSUP;
    }
    if (cap < MF_SEAL_HEADER_MAX) {
        return -ENOBUFS;
    }
    mf_seal_wipe(z);
    rc = c->random(c->ctx, pt, sizeof(pt));    /* Kseg then Kmac, in one draw */
    if (rc != 0) {
        return rc;
    }
    memcpy(z->kseg, pt, MF_GCM_KEY);
    memcpy(z->kmac, pt + MF_GCM_KEY, 32);

    z->ids[0] = (uint8_t)n;
    memcpy(z->ids + 1, sec->device_id, n);
    put32(z->ids + 1 + n, rec);
    put32(z->ids + 1 + n + 4, seq);
    z->ids_len = (uint8_t)(1 + n + 8);

    memcpy(hdr, MF_SEAL_MAGIC, 4);
    hdr[4] = MF_SEAL_VERSION;
    hdr[5] = MF_SEAL_SUITE;
    hdr[6] = sec->has_viewer ? MF_SEAL_F_VIEWER : 0;
    hdr[7] = (uint8_t)n;
    memcpy(hdr + 8, sec->device_id, n);
    put32(hdr + 8 + n, rec);
    put32(hdr + 12 + n, seq);
    o = 16 + n;
    memcpy(hdr + o, sec->kid_d, MF_KID_LEN);
    memcpy(hdr + o + 4, sec->kid_s, MF_KID_LEN);
    if (sec->has_viewer) {
        memcpy(hdr + o + 8, sec->kid_v, MF_KID_LEN);
    } else {
        memset(hdr + o + 8, 0, MF_KID_LEN);
    }
    ctx_len = o + 12;                          /* what both wraps authenticate as AAD */
    o = ctx_len;

    memcpy(info, INFO_PREFIX, sizeof(INFO_PREFIX) - 1);
    info[sizeof(INFO_PREFIX) - 1] = 'S';
    rc = mf_hpke_seal_auth(c, sec->dev_key, sec->dev_pub, sec->server_pub, info, sizeof(info), hdr, ctx_len, pt, sizeof(pt), hdr + o, hdr + o + MF_P256_PUB);
    o += MF_P256_PUB + sizeof(pt) + MF_HPKE_TAG;
    if (rc == 0 && sec->has_viewer) {
        info[sizeof(INFO_PREFIX) - 1] = 'V';
        rc = mf_hpke_seal_auth(c, sec->dev_key, sec->dev_pub, sec->viewer_pub, info, sizeof(info), hdr, ctx_len, pt, MF_GCM_KEY, hdr + o,
                               hdr + o + MF_P256_PUB);
        o += MF_P256_PUB + MF_GCM_KEY + MF_HPKE_TAG;
    }
    memset(pt, 0, sizeof(pt));
    if (rc != 0) {
        mf_seal_wipe(z);
        return rc;
    }
    z->active = true;
    return (int)o;
}

/* Seal the plaintext collected so far into z->out. `last` sets the final flag. */
static int seal_block(mf_seal_t *z, mf_sec_t *sec, bool last)
{
    const mf_crypto_t *c = sec->cr;
    uint8_t nonce[MF_GCM_NONCE] = {0};
    uint8_t aad[sizeof(z->ids) + MF_SEAL_BLOCK_HEAD];
    uint8_t *ct = z->out + MF_SEAL_BLOCK_HEAD;
    uint8_t *tag = ct + z->pt_len;
    uint8_t mac[32];
    mf_hmac_t h;
    int rc;

    put32(z->out, z->idx | (last ? MF_SEAL_IDX_FINAL : 0));
    z->out[4] = z->npk;
    put32(nonce + 8, z->idx);
    memcpy(aad, z->ids, z->ids_len);
    memcpy(aad + z->ids_len, z->out, MF_SEAL_BLOCK_HEAD);
    rc = c->gcm_seal(c->ctx, z->kseg, nonce, aad, (size_t)z->ids_len + MF_SEAL_BLOCK_HEAD, z->pt, z->pt_len, ct, tag);
    if (rc != 0) {
        return rc;
    }
    mf_hmac_init(&h, z->kmac, sizeof(z->kmac));
    mf_hmac_update(&h, MAC_TAG, 4);
    mf_hmac_update(&h, aad, (size_t)z->ids_len + MF_SEAL_BLOCK_HEAD);
    mf_hmac_update(&h, ct, (size_t)z->pt_len + MF_GCM_TAG);        /* the ciphertext and its tag */
    mf_hmac_final(&h, mac);
    memcpy(tag + MF_GCM_TAG, mac, MF_SEAL_MAC_LEN);
    z->idx++;
    return (int)(MF_SEAL_BLOCK_HEAD + z->pt_len + MF_SEAL_BLOCK_TAIL);
}

int mf_seal_add(mf_seal_t *z, mf_sec_t *sec, const uint8_t *packet, uint16_t len)
{
    int out = 0;

    if (!z->active) {
        return -EINVAL;
    }
    if (len == 0 || (unsigned)len + 2u > MF_SEAL_BLOCK_PT) {
        return -EMSGSIZE;
    }
    if (z->pt_len + 2u + len > MF_SEAL_BLOCK_PT || z->npk == 255) {
        out = seal_block(z, sec, false);
        if (out < 0) {
            return out;
        }
        z->pt_len = 0;
        z->npk = 0;
        /* the closed block is in z->out; the new packet goes into z->pt, which the sealing no longer needs */
    }
    z->pt[z->pt_len] = (uint8_t)(len >> 8);
    z->pt[z->pt_len + 1] = (uint8_t)len;
    memcpy(z->pt + z->pt_len + 2, packet, len);
    z->pt_len = (uint16_t)(z->pt_len + 2u + len);
    z->npk++;
    return out;
}

int mf_seal_finish(mf_seal_t *z, mf_sec_t *sec)
{
    int rc;

    if (!z->active) {
        return -EINVAL;
    }
    rc = seal_block(z, sec, true);
    memset(z->kseg, 0, sizeof(z->kseg));
    memset(z->kmac, 0, sizeof(z->kmac));
    memset(z->pt, 0, sizeof(z->pt));
    z->active = false;
    return rc;
}
