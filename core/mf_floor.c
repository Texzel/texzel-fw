#include "mf_floor.h"

#include <errno.h>
#include <string.h>

#include "mf_crc32.h"
#include "mf_update.h"

#define REC_MAGIC "MFL1"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void copy_version(char *dst, const char *src)
{
    size_t n = strlen(src);

    if (n >= MF_VERSION_MAX) {
        n = MF_VERSION_MAX - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* layout: magic 4, version 24, floor 24, crc32 of the first 52 bytes */
int mf_floor_rec_encode(const mf_floor_rec_t *r, uint8_t out[MF_FLOOR_REC_LEN])
{
    if (memchr(r->version, '\0', sizeof(r->version)) == NULL || memchr(r->floor, '\0', sizeof(r->floor)) == NULL) {
        return -EINVAL;
    }
    memset(out, 0, MF_FLOOR_REC_LEN);
    memcpy(out, REC_MAGIC, 4);
    memcpy(out + 4, r->version, MF_VERSION_MAX);
    memcpy(out + 28, r->floor, MF_VERSION_MAX);
    put32(out + 52, mf_crc32(0, out, 52));
    return MF_FLOOR_REC_LEN;
}

bool mf_floor_rec_decode(const uint8_t *buf, size_t len, mf_floor_rec_t *out)
{
    if (len != MF_FLOOR_REC_LEN || memcmp(buf, REC_MAGIC, 4) != 0 || get32(buf + 52) != mf_crc32(0, buf, 52)) {
        return false;
    }
    if (memchr(buf + 4, '\0', MF_VERSION_MAX) == NULL || memchr(buf + 28, '\0', MF_VERSION_MAX) == NULL) {
        return false;
    }
    memcpy(out->version, buf + 4, MF_VERSION_MAX);
    memcpy(out->floor, buf + 28, MF_VERSION_MAX);
    return true;
}

bool mf_floor_raise(mf_floor_rec_t *r, const char *version)
{
    mf_ver_t have, want;

    if (!mf_ver_parse(version, &want)) {
        return false;
    }
    if (mf_ver_parse(r->floor, &have) && mf_ver_cmp(&want, &have) <= 0) {
        return false;
    }
    copy_version(r->floor, version);
    return true;
}

void mf_floor_report(const mf_floor_rec_t *rec, const char *own, mf_update_report_t *out)
{
    memset(out, 0, sizeof(*out));
    if (rec == NULL) {
        return;
    }
    out->state = MF_UPD_KEPT;
    copy_version(out->version, own);
}

const char *mf_upd_state_name(mf_upd_state_t s)
{
    return s == MF_UPD_KEPT ? "kept" : "";
}
