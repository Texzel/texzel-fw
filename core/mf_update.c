#include "mf_update.h"

#include <string.h>

#include "mf_sha256.h"

bool mf_ver_parse(const char *s, mf_ver_t *v)
{
    unsigned long part[3];

    if (s == NULL) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        unsigned long n = 0;
        int digits = 0;

        while (*s >= '0' && *s <= '9') {
            n = n * 10u + (unsigned long)(*s - '0');
            if (++digits > 5 || n > 65535u) {
                return false;
            }
            s++;
        }
        if (digits == 0 || (i < 2 && *s++ != '.')) {
            return false;
        }
        part[i] = n;
    }
    if (*s != '\0') {
        return false;
    }
    v->major = (uint16_t)part[0];
    v->minor = (uint16_t)part[1];
    v->revision = (uint16_t)part[2];
    return true;
}

int mf_ver_cmp(const mf_ver_t *a, const mf_ver_t *b)
{
    if (a->major != b->major) {
        return a->major < b->major ? -1 : 1;
    }
    if (a->minor != b->minor) {
        return a->minor < b->minor ? -1 : 1;
    }
    if (a->revision != b->revision) {
        return a->revision < b->revision ? -1 : 1;
    }
    return 0;
}

#define IMG_HDR_MAGIC 0x96f3b83du
#define IMG_HDR_VER_OFF 20                             /* magic 4, load address 4, header size 2, protected TLV size 2, image size 4, flags 4 */

bool mf_img_hdr_version(const uint8_t *hdr, size_t len, mf_ver_t *v)
{
    uint32_t magic;

    if (hdr == NULL || len < MF_IMG_HDR_LEN) {
        return false;
    }
    magic = (uint32_t)hdr[0] | (uint32_t)hdr[1] << 8 | (uint32_t)hdr[2] << 16 | (uint32_t)hdr[3] << 24;
    if (magic != IMG_HDR_MAGIC) {
        return false;
    }
    v->major = hdr[IMG_HDR_VER_OFF];
    v->minor = hdr[IMG_HDR_VER_OFF + 1];
    v->revision = (uint16_t)(hdr[IMG_HDR_VER_OFF + 2] | hdr[IMG_HDR_VER_OFF + 3] << 8);
    return true;
}

mf_update_refusal_t mf_update_image_check(const uint8_t *chunk, size_t len, const char *running, const char *floor, const char *min_version)
{
    mf_ver_t img, lim;

    if (!mf_img_hdr_version(chunk, len, &img)) {
        return MF_UPDATE_E_BAD_IMAGE;
    }
    if (mf_ver_parse(min_version, &lim) && mf_ver_cmp(&img, &lim) < 0) {
        return MF_UPDATE_E_DOWNGRADE;
    }
    if (mf_ver_parse(floor, &lim) && mf_ver_cmp(&img, &lim) < 0) {
        return MF_UPDATE_E_DOWNGRADE;
    }
    if (mf_ver_parse(running, &lim) && mf_ver_cmp(&img, &lim) < 0) {
        return MF_UPDATE_E_DOWNGRADE;
    }
    return MF_UPDATE_OK;
}

#define IMG_HDR_SIZE_OFF 8
#define IMG_HDR_PROT_OFF 10
#define IMG_HDR_IMGSZ_OFF 12
#define IMG_TLV_MAGIC 0x6907u

static uint32_t le16(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | le16(p + 2) << 16;
}

bool mf_img_body_len(const uint8_t *hdr, size_t len, uint32_t *body)
{
    uint64_t total;

    if (hdr == NULL || len < MF_IMG_HDR_LEN || le32(hdr) != IMG_HDR_MAGIC) {
        return false;
    }
    total = (uint64_t)le16(hdr + IMG_HDR_SIZE_OFF) + le32(hdr + IMG_HDR_IMGSZ_OFF) + le16(hdr + IMG_HDR_PROT_OFF);
    if (le16(hdr + IMG_HDR_SIZE_OFF) < MF_IMG_HDR_LEN || total > 0x7FFFFFFFu) {
        return false;
    }
    *body = (uint32_t)total;
    return true;
}

bool mf_img_tlv_len(const uint8_t *info, size_t len, uint32_t *tot)
{
    if (info == NULL || len < 4 || le16(info) != IMG_TLV_MAGIC || le16(info + 2) < 4) {
        return false;
    }
    *tot = le16(info + 2);
    return true;
}

bool mf_hex32(const char *hex, uint8_t out[32])
{
    if (hex == NULL || strlen(hex) != 64) {
        return false;
    }
    for (int i = 0; i < 64; i++) {
        char c = hex[i];
        uint8_t v;

        if (c >= '0' && c <= '9') {
            v = (uint8_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v = (uint8_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v = (uint8_t)(c - 'A' + 10);
        } else {
            return false;
        }
        if (i % 2 == 0) {
            out[i / 2] = (uint8_t)(v << 4);
        } else {
            out[i / 2] |= v;
        }
    }
    return true;
}

/* SHA-256 of [0, total) as `rd` gives it, 256 bytes at a time. */
static bool hash_range(mf_slot_read_fn rd, void *ctx, uint32_t total, uint8_t digest[32])
{
    uint8_t buf[256];
    uint32_t off = 0;
    mf_sha256_t sha;

    mf_sha256_init(&sha);
    while (off < total) {
        size_t n = total - off < sizeof(buf) ? (size_t)(total - off) : sizeof(buf);

        if (rd(ctx, off, buf, n) != 0) {
            return false;
        }
        mf_sha256_update(&sha, buf, n);
        off += (uint32_t)n;
    }
    mf_sha256_final(&sha, digest);
    return true;
}

/* The hash of the image in a slot: header to the end of the unprotected TLV area. */
bool mf_update_image_sha256(mf_slot_read_fn rd, void *ctx, uint32_t slot_size, uint8_t digest[32])
{
    uint8_t buf[MF_IMG_HDR_LEN];
    uint32_t body, tlv;

    if (rd(ctx, 0, buf, MF_IMG_HDR_LEN) != 0 || !mf_img_body_len(buf, MF_IMG_HDR_LEN, &body)) {
        return false;
    }
    if (body > slot_size || slot_size - body < 4 || rd(ctx, body, buf, 4) != 0 || !mf_img_tlv_len(buf, 4, &tlv) || tlv > slot_size - body) {
        return false;
    }
    return hash_range(rd, ctx, body + tlv, digest);
}

bool mf_image_tag_valid(uint32_t length, uint32_t length_inv, uint32_t flash_size)
{
    return length == (uint32_t)~length_inv && length >= MF_IMAGE_TAG_MIN_LENGTH && length <= flash_size;
}

bool mf_update_flat_sha256(mf_slot_read_fn rd, void *ctx, uint32_t length, uint8_t digest[32])
{
    return hash_range(rd, ctx, length, digest);
}

mf_update_refusal_t mf_update_slot_check(mf_slot_read_fn rd, void *ctx, uint32_t slot_size, const uint8_t *approved, const char *running, const char *floor,
                                         const char *min_version)
{
    uint8_t buf[256];
    uint8_t digest[32];
    uint32_t body, tlv, total, off = 0;
    mf_sha256_t sha;
    mf_update_refusal_t why;
    uint8_t diff = 0;

    if (approved == NULL) {
        return MF_UPDATE_E_NO_HASH;
    }
    if (rd(ctx, 0, buf, MF_IMG_HDR_LEN) != 0 || !mf_img_body_len(buf, MF_IMG_HDR_LEN, &body)) {
        return MF_UPDATE_E_BAD_IMAGE;
    }
    why = mf_update_image_check(buf, MF_IMG_HDR_LEN, running, floor, min_version);
    if (why != MF_UPDATE_OK) {
        return why;
    }
    if (body > slot_size || slot_size - body < 4 || rd(ctx, body, buf, 4) != 0 || !mf_img_tlv_len(buf, 4, &tlv) || tlv > slot_size - body) {
        return MF_UPDATE_E_BAD_IMAGE;
    }
    total = body + tlv;
    mf_sha256_init(&sha);
    while (off < total) {
        size_t n = total - off < sizeof(buf) ? (size_t)(total - off) : sizeof(buf);

        if (rd(ctx, off, buf, n) != 0) {
            return MF_UPDATE_E_BAD_IMAGE;
        }
        mf_sha256_update(&sha, buf, n);
        off += (uint32_t)n;
    }
    mf_sha256_final(&sha, digest);
    for (int i = 0; i < 32; i++) {
        diff |= (uint8_t)(digest[i] ^ approved[i]);
    }
    return diff == 0 ? MF_UPDATE_OK : MF_UPDATE_E_HASH;
}

void mf_update_init(mf_update_t *u)
{
    memset(u, 0, sizeof(*u));
}

mf_update_refusal_t mf_update_check(mf_update_target_t target, const mf_update_state_t *s)
{
    if (target != MF_UPDATE_USB && target != MF_UPDATE_BLE) {
        return MF_UPDATE_E_UNSUPPORTED;
    }
    if (target == MF_UPDATE_USB && !s->usb_supported) {
        return MF_UPDATE_E_UNSUPPORTED;
    }
    if (target == MF_UPDATE_BLE && !s->ble_supported) {
        return MF_UPDATE_E_UNSUPPORTED;
    }
    if (s->recording) {
        return MF_UPDATE_E_RECORDING;
    }
    if (!s->have_hash) {
        return MF_UPDATE_E_NO_HASH;
    }
    if (s->copy_guard) {
        /* the charger does not excuse a low cell here: the cable can be pulled during the copy, and then the cell must finish it */
        mf_update_refusal_t g = mf_update_copy_check(s->usb_present, s->battery_pct);

        if (g != MF_UPDATE_OK) {
            return g;
        }
    }
    /* a write of the second slot takes minutes: a cell that cannot be read, or is low, is refused unless the charger is in */
    if (!s->charging && (s->battery_pct < 0 || s->battery_pct < MF_UPDATE_MIN_BATTERY_PCT)) {
        return MF_UPDATE_E_BATTERY;
    }
    if (target == MF_UPDATE_USB && !s->usb_present) {
        return MF_UPDATE_E_NO_USB;
    }
    return MF_UPDATE_OK;
}

mf_update_refusal_t mf_update_copy_check(bool usb_present, int battery_pct)
{
    if (!usb_present) {
        return MF_UPDATE_E_NEED_CABLE;
    }
    if (battery_pct < MF_UPDATE_COPY_MIN_BATTERY_PCT) {            /* -1, a cell that cannot be read, is below the limit too */
        return MF_UPDATE_E_BATTERY;
    }
    return MF_UPDATE_OK;
}

int mf_update_copy_rc(mf_update_refusal_t why)
{
    switch (why) {
    case MF_UPDATE_E_NEED_CABLE:
        return MF_UPDATE_E_NEED_CABLE_RC;
    case MF_UPDATE_E_BATTERY:
        return MF_UPDATE_E_LOW_BATTERY_RC;
    case MF_UPDATE_E_DOWNGRADE:
        return MF_UPDATE_E_DOWNGRADE_RC;
    case MF_UPDATE_E_BAD_IMAGE:
        return MF_UPDATE_E_BAD_IMAGE_RC;
    case MF_UPDATE_E_HASH:
        return MF_UPDATE_E_HASH_RC;
    case MF_UPDATE_E_NO_HASH:
        return MF_UPDATE_E_NO_HASH_RC;
    default:
        return 0;
    }
}

const char *mf_update_target_name(mf_update_target_t target)
{
    switch (target) {
    case MF_UPDATE_USB:
        return "usb";
    case MF_UPDATE_BLE:
        return "ble";
    default:
        return "";
    }
}

mf_update_target_t mf_update_target_parse(const char *name)
{
    if (strcmp(name, "usb") == 0) {
        return MF_UPDATE_USB;
    }
    if (strcmp(name, "ble") == 0) {
        return MF_UPDATE_BLE;
    }
    return MF_UPDATE_NONE;
}

const char *mf_update_reason(mf_update_refusal_t why)
{
    switch (why) {
    case MF_UPDATE_E_RECORDING:
        return "recording";
    case MF_UPDATE_E_BATTERY:
        return "battery";
    case MF_UPDATE_E_NO_USB:
        return "no_usb";
    case MF_UPDATE_E_UNSUPPORTED:
        return "unsupported";
    case MF_UPDATE_E_NEED_CABLE:
        return "need_cable";
    case MF_UPDATE_E_DOWNGRADE:
        return "downgrade";
    case MF_UPDATE_E_BAD_IMAGE:
        return "bad_image";
    case MF_UPDATE_E_NO_HASH:
        return "no_hash";
    case MF_UPDATE_E_HASH:
        return "hash";
    case MF_UPDATE_OK:
        break;
    }
    return "ok";
}

void mf_update_open_ble(mf_update_t *u, uint64_t now_ms)
{
    u->ble_open = true;
    u->ble_until_ms = now_ms + MF_UPDATE_BLE_WINDOW_MS;
}

void mf_update_close_ble(mf_update_t *u)
{
    u->ble_open = false;
    u->ble_until_ms = 0;
}

bool mf_update_ble_open(mf_update_t *u, uint64_t now_ms)
{
    if (u->ble_open && now_ms >= u->ble_until_ms) {
        mf_update_close_ble(u);
    }
    return u->ble_open;
}

uint32_t mf_update_next_ms(const mf_update_t *u, uint64_t now_ms)
{
    if (!u->ble_open) {
        return UINT32_MAX;
    }
    return u->ble_until_ms <= now_ms ? 0u : (uint32_t)(u->ble_until_ms - now_ms);
}
