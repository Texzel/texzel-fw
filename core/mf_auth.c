#include "mf_auth.h"

#include <string.h>

#include "mf_b64u.h"
#include "mf_json.h"
#include "mf_sha256.h"

#define TOKENS 256

int mf_auth_need(uint8_t kind)
{
    switch (kind) {
    case MF_CMD_CONFIRM:
    case MF_CMD_SET_POLICY:
    case MF_CMD_SET_ORDER:
    case MF_CMD_HANDOVER:
    case MF_CMD_FORMAT_CARD:
    case MF_CMD_POWER_OFF:
    case MF_CMD_CAPTURE:
    case MF_CMD_UNPAIR:
    case MF_CMD_SET_VIEWER:
    case MF_CMD_UPDATE_MODE:
    case MF_CMD_LISTEN:                /* opens the microphone */
    case MF_CMD_CUE:                   /* makes the device buzz and beep; signed so that a relay cannot be used to annoy or to signal */
        return 1;
    case MF_CMD_READ_SEGMENT:
    case MF_CMD_FORGET_PHONE:
        return 2;
    default:
        return 0;                      /* mark_sent, ack_priority, release, set_time, offer */
    }
}

const char *mf_auth_reason(mf_auth_err_t e)
{
    switch (e) {
    case MF_AUTH_OK:
        return "ok";
    case MF_AUTH_NO_SIG:
        return "none";
    case MF_AUTH_BAD_FORMAT:
        return "format";
    case MF_AUTH_NO_KEY:
        return "no_key";
    case MF_AUTH_BAD_SIG:
        return "signature";
    case MF_AUTH_REPLAY:
        return "replay";
    case MF_AUTH_EXPIRED:
        return "expired";
    case MF_AUTH_ROLE:
        return "role";
    case MF_AUTH_STORE:
        return "store";
    }
    return "format";
}

mf_auth_err_t mf_auth_allow(const mf_sec_t *s, const mf_auth_t *a, uint8_t kind)
{
    int need = mf_auth_need(kind);

    if (!mf_sec_enrolled(s) || need == 0) {
        return MF_AUTH_OK;
    }
    if (a->role == 0) {
        return MF_AUTH_NO_SIG;
    }
    if (a->role == 's' || (a->role == 'v' && need == 2)) {
        return MF_AUTH_OK;
    }
    return MF_AUTH_ROLE;
}

static void be64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)(v >> (56 - 8 * i));
    }
}

/* The seconds the recorder believes it is: the highest iat it has accepted, plus the time its own clock has run since. 0 when it has seen none. */
static uint64_t now_est(const mf_sec_t *s, uint64_t mono_ms)
{
    if (s->trust_s == 0) {
        return 0;
    }
    return s->trust_s + (mono_ms > s->trust_mono_ms ? (mono_ms - s->trust_mono_ms) / 1000u : 0u);
}

int mf_auth_open(mf_sec_t *s, const char *msg, int len, uint64_t mono_ms, mf_auth_t *a)
{
    mf_jtok_t tok[TOKENS];
    mf_jdoc_t d;
    int t, m;
    int64_t ctr, iat = 0, exp = 0;
    char kid[4], sigtxt[MF_B64U_LEN(MF_ECDSA_SIG) + 2];
    uint8_t sig[MF_ECDSA_SIG], hash[32], be[24];
    mf_sha256_t h;
    const uint8_t *pub;
    uint64_t *last;
    uint8_t role;
    int n;

    memset(a, 0, sizeof(*a));
    a->inner = msg;
    a->inner_len = len;
    if (mf_json_parse(&d, msg, (size_t)len, tok, TOKENS) < 0 || d.tok[0].type != MF_J_OBJ || !mf_json_streq(&d, mf_json_get(&d, 0, "cmd"), "signed")) {
        return MF_AUTH_OK;             /* not an envelope: a plain command, or text the command parser will refuse */
    }
    m = mf_json_get(&d, 0, "m");
    if (m < 0 || d.tok[m].type != MF_J_OBJ || !mf_json_int(&d, mf_json_get(&d, 0, "ctr"), &ctr) || ctr < 0 ||
        !mf_json_str(&d, mf_json_get(&d, 0, "kid"), kid, sizeof(kid)) || kid[1] != '\0' || (kid[0] != 's' && kid[0] != 'v') ||
        !mf_json_str(&d, mf_json_get(&d, 0, "sig"), sigtxt, sizeof(sigtxt)) || mf_b64u_decode(sigtxt, strlen(sigtxt), sig, sizeof(sig)) != (int)MF_ECDSA_SIG) {
        return MF_AUTH_BAD_FORMAT;
    }
    role = (uint8_t)kid[0];
    t = mf_json_get(&d, 0, "iat");
    if (t >= 0 && (!mf_json_int(&d, t, &iat) || iat < 0)) {
        return MF_AUTH_BAD_FORMAT;
    }
    t = mf_json_get(&d, 0, "exp");
    if (t >= 0 && (!mf_json_int(&d, t, &exp) || exp < 0)) {
        return MF_AUTH_BAD_FORMAT;
    }
    if (role == 's' ? (iat == 0 || exp < iat || (uint64_t)(exp - iat) > MF_AUTH_MAX_TTL_S) : (iat != 0 || exp != 0)) {
        return MF_AUTH_BAD_FORMAT;
    }
    if (!mf_sec_enrolled(s) || (role == 'v' && !s->has_viewer) || !s->cr || !s->cr->ecdsa_verify) {
        return MF_AUTH_NO_KEY;
    }
    pub = role == 's' ? s->server_pub : s->viewer_pub;
    last = role == 's' ? &s->ctr_s : &s->ctr_v;

    mf_sha256_init(&h);
    mf_sha256_update(&h, MF_AUTH_PREIMAGE_TAG, sizeof(MF_AUTH_PREIMAGE_TAG) - 1);
    mf_sha256_update(&h, "\0", 1);
    mf_sha256_update(&h, &role, 1);
    n = (int)strlen(s->device_id);
    be[0] = (uint8_t)n;
    mf_sha256_update(&h, be, 1);
    mf_sha256_update(&h, s->device_id, (size_t)n);
    be64(be, (uint64_t)ctr);
    be64(be + 8, (uint64_t)iat);
    be64(be + 16, (uint64_t)exp);
    mf_sha256_update(&h, be, 24);
    mf_sha256_update(&h, msg + d.tok[m].start, (size_t)(d.tok[m].end - d.tok[m].start));
    mf_sha256_final(&h, hash);
    if (s->cr->ecdsa_verify(s->cr->ctx, pub, hash, sig) != 0) {
        return MF_AUTH_BAD_SIG;
    }
    if ((uint64_t)ctr <= *last) {
        return MF_AUTH_REPLAY;
    }
    if (role == 's' && s->trust_s != 0 && now_est(s, mono_ms) > (uint64_t)exp) {
        return MF_AUTH_EXPIRED;
    }
    /* Accepted, so the counter (and the time) is spent before the command runs. If it cannot be saved the command does not run: a counter that a reboot
     * forgets is a replay waiting to happen. */
    {
        uint64_t keep_ctr = *last, keep_trust = s->trust_s, keep_mono = s->trust_mono_ms;

        *last = (uint64_t)ctr;
        if (role == 's' && (uint64_t)iat > s->trust_s) {
            s->trust_s = (uint64_t)iat;
            s->trust_mono_ms = mono_ms;
        }
        if (mf_sec_save(s) != 0) {
            *last = keep_ctr;
            s->trust_s = keep_trust;
            s->trust_mono_ms = keep_mono;
            return MF_AUTH_STORE;
        }
    }
    a->role = role;
    a->ctr = (uint64_t)ctr;
    a->iat = (uint64_t)iat;
    a->exp = (uint64_t)exp;
    a->inner = msg + d.tok[m].start;
    a->inner_len = d.tok[m].end - d.tok[m].start;
    return MF_AUTH_OK;
}
