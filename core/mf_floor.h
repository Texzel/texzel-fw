/*
 * The version floor and the update record (docs/ota-ble.md).
 *
 * The stock bootloaders have no usable downgrade counter, so the application keeps one in software: the floor is the newest version that this recorder has
 * run for MF_FLOOR_RAISE_MS, or that a signed update_mode command named in `min_version`. The Bluetooth door refuses an image below it (core/mf_update.h).
 *
 * The record is a small blob in the settings, so it survives an image copy. It holds the version that wrote it last and the floor. At start the application
 * reads it and tells the server what happened (capability "update": "kept"). The stock bootloaders swap nothing and revert nothing, so an image that starts
 * stays. There is no trial boot and no confirm step.
 *
 *   no record                       a first start, or an image from before this record: nothing to say. The record is written after the first minute.
 *   a record from any version       "kept", with the version of the running image (an update ended, or the same image started again).
 *
 * Plain C, no platform header. The caller owns the clock.
 */
#ifndef MF_FLOOR_H
#define MF_FLOOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MF_FLOOR_RAISE_MS (60u * 1000u)        /* the image must have run this long before its version becomes the floor: a start that crashes at once never raises it */
#define MF_VERSION_MAX 24                      /* the same size as the capability record's fw_version */

typedef enum { MF_UPD_NONE = 0, MF_UPD_KEPT } mf_upd_state_t;

typedef struct {
    char version[MF_VERSION_MAX];              /* the version of the image that wrote the record */
    char floor[MF_VERSION_MAX];                /* the newest version this recorder has kept. Empty when none. */
} mf_floor_rec_t;

#define MF_FLOOR_REC_LEN 56

int mf_floor_rec_encode(const mf_floor_rec_t *r, uint8_t out[MF_FLOOR_REC_LEN]);           /* the length, or a negative errno */
bool mf_floor_rec_decode(const uint8_t *buf, size_t len, mf_floor_rec_t *out);               /* false for a short, damaged or unknown blob */

/* Raise the floor to `version` when that is newer than the floor. An unparsable version changes nothing. True when the floor changed. */
bool mf_floor_raise(mf_floor_rec_t *r, const char *version);

typedef struct {
    mf_upd_state_t state;
    char version[MF_VERSION_MAX];
} mf_update_report_t;

/* What the capability record says at start. `rec` is NULL when nothing is stored. `own` is the version of the running image. */
void mf_floor_report(const mf_floor_rec_t *rec, const char *own, mf_update_report_t *out);

/* The wire name ("kept"). NONE is the empty string. */
const char *mf_upd_state_name(mf_upd_state_t s);

#endif /* MF_FLOOR_H */
