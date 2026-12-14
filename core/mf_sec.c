#include "mf_sec.h"

#include <errno.h>
#include <string.h>

#include "mf_b64u.h"
#include "mf_crc32.h"
#include "mf_json.h"
#include "mf_sha256.h"

static void put64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static uint64_t get64(const uint8_t *p)
{
    uint64_t v = 0;

    for (int i = 7; i >= 0; i--) {
        v = (v << 8) | p[i];
    }
    return v;
}

void mf_sec_kid(const uint8_t pub[MF_P256_PUB], uint8_t kid[MF_KID_LEN])
{
    mf_sha256_t h;
    uint8_t d[32];

    mf_sha256_init(&h);
    mf_sha256_update(&h, pub, MF_P256_PUB);
    mf_sha256_final(&h, d);
    memcpy(kid, d, MF_KID_LEN);
}

void mf_sec_init(mf_sec_t *s, const mf_crypto_t *cr, const mf_kv_t *kv, const char *device_id)
{
    memset(s, 0, sizeof(*s));
    s->cr = cr;
    s->kv = kv;
    strncpy(s->device_id, device_id, sizeof(s->device_id) - 1);
}

static void kids(mf_sec_t *s)
{
    if (s->has_server) {
        mf_sec_kid(s->server_pub, s->kid_s);
    }
    if (s->has_viewer) {
        mf_sec_kid(s->viewer_pub, s->kid_v);
    }
}

static void load(mf_sec_t *s)
{
    uint8_t b[MF_SEC_STATE_LEN + 8];
    int n;
    uint32_t crc;

    if (!s->kv || !s->kv->read) {
        return;
    }
    n = s->kv->read(s->kv->ctx, b, sizeof(b));
    if (n != (int)MF_SEC_STATE_LEN || b[4] != MF_SEC_FORMAT) {
        return;
    }
    crc = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    if (crc != mf_crc32(0, b + 4, MF_SEC_STATE_LEN - 4)) {
        return;                                /* a damaged blob is a blank state: the recorder falls back to not enrolled, never to a half key */
    }
    s->has_server = (b[5] & 1u) != 0;
    s->has_viewer = (b[5] & 2u) != 0;
    if (s->has_server) {
        memcpy(s->server_pub, b + 6, MF_P256_PUB);
    }
    if (s->has_viewer) {
        memcpy(s->viewer_pub, b + 71, MF_P256_PUB);
    }
    s->ctr_s = get64(b + 136);
    s->ctr_v = get64(b + 144);
    s->trust_s = get64(b + 152);
    s->trust_mono_ms = 0;                      /* the monotonic clock restarts at boot: trust_s is a floor, and time counts up from it */
}

int mf_sec_start(mf_sec_t *s)
{
    int rc = 0;

    if (s->cr && s->cr->device_key) {
        rc = s->cr->device_key(s->cr->ctx, &s->dev_key, s->dev_pub);
        s->dev_ok = rc == 0;
        if (s->dev_ok) {
            mf_sec_kid(s->dev_pub, s->kid_d);
        }
    }
    load(s);
    kids(s);
    return rc;
}

int mf_sec_renew_device_key(mf_sec_t *s)
{
    mf_key_t key;
    uint8_t pub[MF_P256_PUB];
    int rc;

    if (!s->cr || !s->cr->device_key_renew) {
        return -ENOTSUP;
    }
    rc = s->cr->device_key_renew(s->cr->ctx, &key, pub);
    if (rc != 0) {
        return rc;
    }
    s->dev_key = key;
    memcpy(s->dev_pub, pub, MF_P256_PUB);
    s->dev_ok = true;
    mf_sec_kid(s->dev_pub, s->kid_d);
    return 0;
}

bool mf_sec_enrolled(const mf_sec_t *s)
{
    return s->has_server;
}

bool mf_sec_sealing(const mf_sec_t *s)
{
    return s->has_server && s->dev_ok && s->cr && s->cr->gcm_seal;
}

int mf_sec_save(mf_sec_t *s)
{
    uint8_t b[MF_SEC_STATE_LEN];
    uint32_t crc;

    if (!s->kv || !s->kv->write) {
        return -ENOTSUP;
    }
    memset(b, 0, sizeof(b));
    b[4] = MF_SEC_FORMAT;
    b[5] = (uint8_t)((s->has_server ? 1u : 0u) | (s->has_viewer ? 2u : 0u));
    if (s->has_server) {
        memcpy(b + 6, s->server_pub, MF_P256_PUB);
    }
    if (s->has_viewer) {
        memcpy(b + 71, s->viewer_pub, MF_P256_PUB);
    }
    put64(b + 136, s->ctr_s);
    put64(b + 144, s->ctr_v);
    put64(b + 152, s->trust_s);
    crc = mf_crc32(0, b + 4, sizeof(b) - 4);
    b[0] = (uint8_t)crc;
    b[1] = (uint8_t)(crc >> 8);
    b[2] = (uint8_t)(crc >> 16);
    b[3] = (uint8_t)(crc >> 24);
    return s->kv->write(s->kv->ctx, b, sizeof(b));
}

bool mf_sec_point_ok(const mf_sec_t *s, const uint8_t pub[MF_P256_PUB])
{
    uint8_t dh[MF_P256_DH];

    if (pub[0] != 0x04 || !s->dev_ok) {
        return false;
    }
    return s->cr->ecdh(s->cr->ctx, s->dev_key, pub, dh) == 0;       /* the backend refuses a point that is not on the curve */
}

int mf_sec_set_server(mf_sec_t *s, const uint8_t server[MF_P256_PUB], const uint8_t *viewer)
{
    mf_sec_t keep = *s;

    if (!mf_sec_point_ok(s, server) || (viewer && !mf_sec_point_ok(s, viewer))) {
        return -EINVAL;
    }
    if (!s->has_server || memcmp(s->server_pub, server, MF_P256_PUB) != 0) {
        s->ctr_s = 0;
        s->trust_s = 0;
        s->trust_mono_ms = 0;
    }
    memcpy(s->server_pub, server, MF_P256_PUB);
    s->has_server = true;
    s->has_viewer = viewer != NULL;
    if (viewer) {
        memcpy(s->viewer_pub, viewer, MF_P256_PUB);
    }
    s->ctr_v = 0;
    kids(s);
    int rc = mf_sec_save(s);

    if (rc != 0) {
        *s = keep;                             /* not saved is not enrolled: the recorder never claims what a reboot would forget */
    }
    return rc;
}

int mf_sec_set_viewer(mf_sec_t *s, const uint8_t *viewer)
{
    mf_sec_t keep = *s;

    if (viewer && !mf_sec_point_ok(s, viewer)) {
        return -EINVAL;
    }
    s->has_viewer = viewer != NULL;
    if (viewer) {
        memcpy(s->viewer_pub, viewer, MF_P256_PUB);
    }
    s->ctr_v = 0;
    kids(s);
    int rc = mf_sec_save(s);

    if (rc != 0) {
        *s = keep;
    }
    return rc;
}

/* ---------------------------------------------------------------- enrollment over the cable */

static void hex8(const uint8_t kid[MF_KID_LEN], char out[9])
{
    static const char H[] = "0123456789abcdef";

    for (unsigned i = 0; i < MF_KID_LEN; i++) {
        out[2 * i] = H[kid[i] >> 4];
        out[2 * i + 1] = H[kid[i] & 15];
    }
    out[8] = '\0';
}

static int reply_set(bool ok, const char *why, const uint8_t *kid, char *out, int cap)
{
    mf_jw_t w;
    char k[9] = "";

    mf_jw_init(&w, out, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "enroll");
    mf_jw_str(&w, "set");
    if (kid) {
        hex8(kid, k);
        mf_jw_key(&w, "kid");
        mf_jw_str(&w, k);
    }
    mf_jw_key(&w, "ok");
    mf_jw_bool(&w, ok);
    if (why) {
        mf_jw_key(&w, "why");
        mf_jw_str(&w, why);
    }
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_enroll_line(mf_sec_t *s, const char *line, int len, bool window_open, char *out, int cap)
{
    mf_jtok_t tok[12];
    mf_jdoc_t d;
    int e;

    if (mf_json_parse(&d, line, (size_t)len, tok, 12) < 0 || d.tok[0].type != MF_J_OBJ) {
        return -1;
    }
    e = mf_json_get(&d, 0, "enroll");
    if (e < 0) {
        return -1;
    }
    if (mf_json_streq(&d, e, "hello")) {
        mf_jw_t w;
        char pub[MF_B64U_LEN(MF_P256_PUB) + 1];
        char kid[9];

        if (!s->dev_ok) {
            return -1;
        }
        /* A new Kd at every enrolment: the first hello of a window (or of a recorder that is not enrolled yet) makes it, and the answer carries it. A hello with the window
         * closed only ends the session, so the next window gets a new key again. A recorder whose backend cannot renew keeps the old key. */
        if (s->has_server && !window_open) {
            s->kd_fresh = false;
        } else if (!s->kd_fresh) {
            if (mf_sec_renew_device_key(s) == 0) {
                s->kd_fresh = true;
            }
        }
        (void)mf_b64u_encode(s->dev_pub, MF_P256_PUB, pub, sizeof(pub));
        hex8(s->kid_d, kid);
        mf_jw_init(&w, out, (size_t)cap);
        mf_jw_obj(&w);
        mf_jw_key(&w, "enrolled");
        mf_jw_bool(&w, s->has_server);
        mf_jw_key(&w, "id");
        mf_jw_str(&w, s->device_id);
        mf_jw_key(&w, "kid");
        mf_jw_str(&w, kid);
        mf_jw_key(&w, "proto");
        mf_jw_u64(&w, 1);
        mf_jw_key(&w, "pub");
        mf_jw_str(&w, pub);
        mf_jw_key(&w, "viewer");
        mf_jw_bool(&w, s->has_viewer);
        mf_jw_end_obj(&w);
        return mf_jw_done(&w);
    }
    if (mf_json_streq(&d, e, "set")) {
        char text[MF_B64U_LEN(MF_P256_PUB) + 2];
        uint8_t server[MF_P256_PUB], viewer[MF_P256_PUB];
        int vt = mf_json_get(&d, 0, "viewer");
        int rc;

        if (s->has_server && !window_open) {
            return reply_set(false, "locked", NULL, out, cap);
        }
        if (!mf_json_str(&d, mf_json_get(&d, 0, "server"), text, sizeof(text)) ||
            mf_b64u_decode(text, strlen(text), server, sizeof(server)) != (int)MF_P256_PUB) {
            return reply_set(false, "key", NULL, out, cap);
        }
        if (vt >= 0 && (!mf_json_str(&d, vt, text, sizeof(text)) || mf_b64u_decode(text, strlen(text), viewer, sizeof(viewer)) != (int)MF_P256_PUB)) {
            return reply_set(false, "key", NULL, out, cap);
        }
        rc = mf_sec_set_server(s, server, vt >= 0 ? viewer : NULL);
        if (rc != 0) {
            return reply_set(false, rc == -EINVAL ? "key" : "save", NULL, out, cap);
        }
        return reply_set(true, NULL, s->kid_s, out, cap);
    }
    return -1;
}
