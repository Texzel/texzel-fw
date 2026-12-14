/*
 * Update mode and the in app update gate (docs/ota-ble.md).
 *
 * The recorder has one mode and runs on the bootloader that the board ships with. That bootloader checks no signature of ours, so the application is the gate
 * on every route that passes through it. A signed update_mode command (the server key, docs/sec10-protocol.md section 6) carries
 *   sha256        the hash of the image that the server approved (the signed image file, from its header to the end of its last TLV block)
 *   min_version   optional: a version floor to keep from now on
 * and this file decides WHEN the recorder opens a door, and what the image must be before the copy starts:
 *   1. the first chunk of the upload is an image header and its version is not below the floor (mf_update_image_check),
 *   2. the cable is in and the cell is high enough (the copy guard),
 *   3. the second slot holds exactly the image that the signed command named (mf_update_slot_check), before `image test` or `image confirm`.
 *
 *   ble   the application keeps running and opens a time window in which its SMP service (image upload) takes requests. Only a bonded, encrypted
 *         and authenticated peer can reach the service at all (the permission table of core/mf_gatt_perm.h); this window is a second lock.
 *   usb   reserved for the SMP service over USB CDC in the application. No board has it yet, so the answer is "unsupported".
 *
 * The recorder refuses while it records, when the cell is low off the charger, and when the board has no such door.
 *
 * Plain C, no platform header. The caller owns the clock.
 */
#ifndef MF_UPDATE_H
#define MF_UPDATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MF_UPDATE_BLE_WINDOW_MS (10u * 60u * 1000u)    /* how long the Bluetooth door stays open after a signed command */
#define MF_UPDATE_MIN_BATTERY_PCT 30                   /* off the charger, a lower cell is refused: a flash write must not die half way */

/*
 * The copy guard of the CV1 and Clip (docs/stock-bootloaders.md section 4a). Their stock bootloader copies the new image over the old one
 * (overwrite only). A power cut in the first words of that copy leaves a CV1 with no image, and the only way back is SWD with the case opened. So the
 * application refuses to start the copy (the image state command and the reset of the SMP service) unless
 *   the cable is in (VBUS), so that a battery that sags or a slip of the hand does not end the copy, AND
 *   the cell reads at least MF_UPDATE_COPY_MIN_BATTERY_PCT, so that if the cable is pulled the cell alone finishes the copy.
 * The copy takes about 15 to 30 s (docs/stock-bootloaders.md section 4a), less than 1 mAh. The level is 50 percent (3.80 V on the curve of ports/zephyr/mf_power.c)
 * because the charger lifts the reading: with the cable in the cell reads up to about 0.1 V (two curve steps, about 25 points) above its rest value, so a reading of
 * 50 percent means a cell of at least 25 percent (3.70 V), which holds the copy a hundred times over and sags a few millivolts at 40 mA.
 */
#define MF_UPDATE_COPY_MIN_BATTERY_PCT 50
#define MF_UPDATE_E_NEED_CABLE_RC 257                  /* the SMP "rc" of a refused image state or reset: the cable is not in (MGMT_ERR_EPERUSER + 1) */
#define MF_UPDATE_E_LOW_BATTERY_RC 258                 /* the SMP "rc" of a refused image state or reset: the cell is below the limit (MGMT_ERR_EPERUSER + 2) */

/*
 * The version floor (docs/ota-ble.md). The stock bootloaders have no usable downgrade counter, so the application keeps one in software.
 *   MF_UPDATE_MIN_VERSION   the first Texzel release. No image below it is ever taken by the Bluetooth door.
 *   the floor               the newest version this recorder has run for a minute (core/mf_floor.h), or that a signed update_mode named in `min_version`. An image
 *                           below it is refused at upload, and again when the second slot is checked before the copy.
 * An image of the same version as the running one is not a downgrade (a rebuild is allowed).
 */
#define MF_UPDATE_MIN_VERSION "4.0.0"
#define MF_UPDATE_E_DOWNGRADE_RC 259                   /* the SMP "rc" of an upload that is older than the floor or the running image (MGMT_ERR_EPERUSER + 3) */
#define MF_UPDATE_E_BAD_IMAGE_RC 260                   /* the SMP "rc" of an upload whose first chunk is not an MCUboot image header (MGMT_ERR_EPERUSER + 4) */
#define MF_UPDATE_E_HASH_RC 261                        /* the SMP "rc" of an image state command when the second slot is not the image that the signed command named (+ 5) */
#define MF_UPDATE_E_NO_HASH_RC 262                     /* the SMP "rc" of an image state command when no signed command named an image (+ 6) */

#define MF_IMG_HDR_LEN 32                              /* the MCUboot image header (struct image_header): magic, load address, sizes, flags, version */

typedef struct {
    uint16_t major, minor, revision;
} mf_ver_t;

/* "major.minor.revision", digits only, each part up to 65535. False for anything else (an empty string, "4.0", "4.0.0-rc1", a build number). */
bool mf_ver_parse(const char *s, mf_ver_t *v);

/* Negative when a is older than b, 0 when equal, positive when newer. */
int mf_ver_cmp(const mf_ver_t *a, const mf_ver_t *b);

/* The version in an MCUboot image header. False when the bytes are not a header (too short, wrong magic). */
bool mf_img_hdr_version(const uint8_t *hdr, size_t len, mf_ver_t *v);

/*
 * The length of an MCUboot image from its header and the TLV block that follows it. The approved hash covers [0, total): the header, the code, the protected TLVs
 * and the unprotected TLV block (which holds the signature). A file with padding after that is not part of the image.
 *   mf_img_body_len   hdr_size + img_size + protect_tlv_size, from the 32 byte header. False for a bad header or a length that does not fit 32 bits.
 *   mf_img_tlv_len    the size of the unprotected TLV block, from its 4 byte info header (magic 0x6907, then the size, which counts those 4 bytes).
 */
bool mf_img_body_len(const uint8_t *hdr, size_t len, uint32_t *body);
bool mf_img_tlv_len(const uint8_t *info, size_t len, uint32_t *tot);

typedef enum { MF_UPDATE_NONE = 0, MF_UPDATE_USB = 1, MF_UPDATE_BLE = 2 } mf_update_target_t;

typedef enum {
    MF_UPDATE_OK = 0,
    MF_UPDATE_E_RECORDING,         /* a segment is open or a capture runs */
    MF_UPDATE_E_BATTERY,           /* off the charger and below the limit, or the cell cannot be read */
    MF_UPDATE_E_NO_USB,            /* the cable is not in: a restart into the bootloader would wait for it on the battery */
    MF_UPDATE_E_UNSUPPORTED,       /* this build has no such door */
    MF_UPDATE_E_DOWNGRADE,         /* the image is older than the floor, the running image or the minimum version */
    MF_UPDATE_E_BAD_IMAGE,         /* the first chunk of the upload is not an MCUboot image header */
    MF_UPDATE_E_NEED_CABLE,        /* copy guard: the bootloader overwrites the old image, and the cable is not in. The app says "Plug in the cable to update". */
    MF_UPDATE_E_NO_HASH,           /* the signed command named no image (no "sha256", or one that is not 64 hex digits) */
    MF_UPDATE_E_HASH,              /* the second slot is not the image that the signed command named */
} mf_update_refusal_t;

/* What the application knows when the command arrives. */
typedef struct {
    bool recording;
    int battery_pct;               /* 0 to 100, or -1 when the board cannot read it */
    bool charging;
    bool usb_present;              /* the cable is in (VBUS) */
    bool usb_supported;            /* the build has the SMP service over USB CDC and a way to open its window */
    bool ble_supported;            /* the build has the SMP service */
    bool copy_guard;               /* the bootloader overwrites the old image with no way back (CV1 and Clip): see MF_UPDATE_COPY_MIN_BATTERY_PCT */
    bool have_hash;                /* the signed command carries the hash of the approved image */
} mf_update_state_t;

/*
 * The check of the first chunk of an upload (offset 0), before one byte goes to the second slot. `running` is this image's version, `floor` the newest version
 * kept (empty when none is stored); an unparsable `floor` or `running` does not count, and an unparsable or empty `min_version` means no minimum. Refusals:
 * MF_UPDATE_E_BAD_IMAGE (not a header) and MF_UPDATE_E_DOWNGRADE (below the minimum, below the floor, or below the running version).
 * This is an early refusal for a clear answer. The lock is the hash check of the second slot (mf_update_slot_check), which runs before the copy starts.
 */
mf_update_refusal_t mf_update_image_check(const uint8_t *chunk, size_t len, const char *running, const char *floor, const char *min_version);

/* Read `len` bytes of the second slot at `off`. 0 on success, negative on a failure. The port gives the flash area, a test gives memory. */
typedef int (*mf_slot_read_fn)(void *ctx, uint32_t off, uint8_t *buf, size_t len);

/*
 * The gate before the copy (docs/ota-ble.md): read the header and the TLV info of the image in the second slot, work out its length, check that it fits `slot_size`,
 * check its version like mf_update_image_check, hash [0, total) with SHA-256 and compare with `approved` (32 bytes, from the signed update_mode command).
 * MF_UPDATE_OK, MF_UPDATE_E_BAD_IMAGE (a read failed, no header, a length that does not fit the slot), MF_UPDATE_E_DOWNGRADE or MF_UPDATE_E_HASH.
 * A NULL `approved` is MF_UPDATE_E_NO_HASH. The comparison takes the same time whatever the digests are.
 */
mf_update_refusal_t mf_update_slot_check(mf_slot_read_fn rd, void *ctx, uint32_t slot_size, const uint8_t *approved, const char *running, const char *floor,
                                         const char *min_version);

/* The SHA-256 of the image in a slot, over the same bytes as the signed command's hash (header to the end of the TLV area). False when the slot holds no image header, or a
 * read fails. The port calls it once at start for the running slot, and the capability record reports it as image_sha256. */
bool mf_update_image_sha256(mf_slot_read_fn rd, void *ctx, uint32_t slot_size, uint8_t digest[32]);

/*
 * The ESP32-S3 boards (docs/ota-ble.md, "The hash of the running image"). Their zephyr.bin is one flat file with no header that says where it ends, so a build step
 * (tools/stamp_image_length.py) writes the length of the whole file into a tag that the application carries in its read only data:
 *   magic       8 bytes, MF_IMAGE_TAG_MAGIC_INIT. Only the build step looks for it. The application never compares it, so the file holds the 8 bytes once.
 *   length      the size of the file in bytes, little endian, written by the build step (0xFFFFFFFF in the ELF, before the step)
 *   length_inv  the same value inverted, so that an unstamped tag (all ones) is not a length
 * The firmware hashes the flash from offset 0 for `length` bytes, which are exactly the bytes the server hashes when the owner uploads that file.
 */
#define MF_IMAGE_TAG_MAGIC_INIT { 'M', 'F', 'I', 'M', 'G', 'L', 'E', 'N' }
#define MF_IMAGE_TAG_LEN 16u
#define MF_IMAGE_TAG_MIN_LENGTH 4096u    /* a stamped file is never smaller than this */

typedef struct {
    uint8_t magic[8];
    uint32_t length;
    uint32_t length_inv;
} mf_image_tag_t;

/* True when the tag was stamped (length_inv is the inverse of length) and the length is between MF_IMAGE_TAG_MIN_LENGTH and `flash_size`. */
bool mf_image_tag_valid(uint32_t length, uint32_t length_inv, uint32_t flash_size);

/* The SHA-256 of the first `length` bytes that `rd` gives (a flat image from offset 0). False when a read fails. */
bool mf_update_flat_sha256(mf_slot_read_fn rd, void *ctx, uint32_t length, uint8_t digest[32]);

/* A hex digest of 64 characters (either case) to 32 bytes. False for anything else. */
bool mf_hex32(const char *hex, uint8_t out[32]);

/* The copy guard at the moment of the copy: the cable is in and the cell is high enough. Refusal reasons: MF_UPDATE_E_NEED_CABLE, MF_UPDATE_E_BATTERY. */
mf_update_refusal_t mf_update_copy_check(bool usb_present, int battery_pct);

/* The SMP code for a refusal of the copy guard (MF_UPDATE_E_NEED_CABLE_RC, MF_UPDATE_E_LOW_BATTERY_RC), 0 for MF_UPDATE_OK. */
int mf_update_copy_rc(mf_update_refusal_t why);

typedef struct {
    bool ble_open;
    uint64_t ble_until_ms;
} mf_update_t;

void mf_update_init(mf_update_t *u);

/* OK, or the first reason the recorder will not open this door now. */
mf_update_refusal_t mf_update_check(mf_update_target_t target, const mf_update_state_t *s);

/* The wire name of a target ("usb", "ble"), and the reverse. Not found is MF_UPDATE_NONE. */
const char *mf_update_target_name(mf_update_target_t target);
mf_update_target_t mf_update_target_parse(const char *name);

/* The reason in the answer: "recording", "battery", "no_usb", "unsupported", "need_cable", "downgrade", "bad_image", "no_hash", "hash". */
const char *mf_update_reason(mf_update_refusal_t why);

/* Open the Bluetooth door for MF_UPDATE_BLE_WINDOW_MS from now (a second command extends it to a full window again). */
void mf_update_open_ble(mf_update_t *u, uint64_t now_ms);
void mf_update_close_ble(mf_update_t *u);

/* True while the door is open. The window closes by itself: a call after its end returns false and closes it. */
bool mf_update_ble_open(mf_update_t *u, uint64_t now_ms);

/* The next time the state needs a look (the window's end), or UINT32_MAX when it does not. */
uint32_t mf_update_next_ms(const mf_update_t *u, uint64_t now_ms);

#endif /* MF_UPDATE_H */
