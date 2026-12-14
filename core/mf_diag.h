/*
 * Field diagnostics: the writer of the dump format (docs/diagnostics.md), statistics, and the logging mode's log.
 *
 * Plain C, no printf of floating point: numbers go out as integers or as fixed point with three decimals. Nothing here names a board or
 * a platform, and nothing here can carry audio unless the owner switched clips on for the run: mf_diag_log_clip() refuses and stores
 * nothing while `clips` is false. No record has a place for a hardware id, a Bluetooth address or a relay id.
 */
#ifndef MF_DIAG_H
#define MF_DIAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mf_hal.h"
#include "mf_proto.h"

#define MF_DIAG_LINE 1024u               /* one record, the header included */
#define MF_DIAG_RING 16384u              /* the logging mode's text ring */
#define MF_DIAG_CLIP_MAX 3072u           /* bytes of encoded audio one clip may carry (about 0.75 s of Opus at 32 kbit/s) */
#define MF_DIAG_CLIP_LINE 4352u          /* a clip record: 3072 bytes as base64 (4096 characters) and the fields around it */
#define MF_DIAG_FORMAT 1

/* ---------------------------------------------------------------- the dump writer */

typedef struct {
    void (*put)(void *ctx, const char *s, size_t n);
    void *ctx;
    uint32_t crc;                        /* of the record lines so far, each with its newline */
    uint32_t lines;
} mf_diag_out_t;

void mf_diag_out_init(mf_diag_out_t *o, void (*put)(void *ctx, const char *s, size_t n), void *ctx);
void mf_diag_begin(mf_diag_out_t *o);                 /* "MFDIAG-BEGIN 1" */
void mf_diag_end(mf_diag_out_t *o);                   /* "MFDIAG-END crc=... lines=..." */
void mf_diag_line(mf_diag_out_t *o, const char *line, size_t len);   /* one record, as built by mf_dl_*, with its newline */

/* A record under construction. The key order of the doc is the order the calls are made in. */
typedef struct {
    char *buf;
    size_t cap, len;
    bool err;
} mf_dl_t;

void mf_dl_init(mf_dl_t *d, char *buf, size_t cap, const char *kind);   /* {"k":"kind" */
void mf_dl_str(mf_dl_t *d, const char *key, const char *val);
void mf_dl_int(mf_dl_t *d, const char *key, int64_t val);
void mf_dl_fix(mf_dl_t *d, const char *key, int64_t milli);             /* milli / 1000, trailing zeros dropped */
void mf_dl_bool(mf_dl_t *d, const char *key, bool val);
void mf_dl_null(mf_dl_t *d, const char *key);
void mf_dl_raw(mf_dl_t *d, const char *key, const char *json);         /* an object that is already JSON */
int mf_dl_done(mf_dl_t *d);                                            /* closes the object with "}\n"; the length, or -1 on overflow */

/* ---------------------------------------------------------------- statistics */

typedef struct {
    uint32_t n, min, med, p95, max;
    uint64_t mean_milli;
} mf_stat_t;

/* Sorts v in place. n may be 0 (all zero). */
void mf_stat_calc(uint32_t *v, uint32_t n, mf_stat_t *out);

/* ---------------------------------------------------------------- records of the benchmark and the header */

typedef struct {
    const char *mode;                    /* "bench" or "log" */
    const char *fw, *model, *board, *mcu, *encoder, *reset;
    bool sim, clips;
    uint32_t scale;                      /* percent of the normal phase durations */
    const char *caps_json;               /* the capability record without device_id, or NULL */
} mf_diag_hdr_t;

/* The capability record as JSON without the `device_id` member (it identifies the unit). */
int mf_diag_caps_json(const mf_capability_t *cap, char *buf, size_t cap_len);

int mf_diag_hdr(mf_diag_out_t *o, const mf_diag_hdr_t *h);
int mf_diag_metric(mf_diag_out_t *o, const char *name, const char *unit, int64_t milli, uint32_t n);
int mf_diag_stat(mf_diag_out_t *o, const char *name, const char *unit, const mf_stat_t *s);
int mf_diag_skip(mf_diag_out_t *o, const char *name, const char *why);
int mf_diag_note(mf_diag_out_t *o, const char *text);
/* mv, pct and ua are negative when unknown (null). ua is the mean current in microamps. */
int mf_diag_phase(mf_diag_out_t *o, const char *name, uint32_t ms, int mv0, int mv1, int pct0, int pct1, int32_t ua);
int mf_diag_done(mf_diag_out_t *o, uint32_t ms, uint32_t phases, uint32_t skipped);

/* ---------------------------------------------------------------- the logging mode */

typedef struct {
    bool enabled;                        /* the owner switched logging on */
    bool clips;                          /* ... and, separately, audio clips; both default off */
    uint32_t boot;                       /* boot counter, from 1 */
    char ring[MF_DIAG_RING];             /* text records, oldest first */
    uint32_t len, lines;
    uint32_t frames, voiced, trig, hang, rej_band, rej_short;
    uint32_t onset_prev;
    bool active_prev;
    float floor_db;
    bool sl_on;                          /* the microphone can sleep: the minute record carries its counters (mf_diag_log_sleep) */
    uint64_t sl_ms, sl_prev_ms;          /* time asleep, in all and at the last minute record */
    uint32_t sl_sp, sl_no, sl_fast, sl_prev_sp, sl_prev_no, sl_prev_fast;
    char sl_off[16];                     /* why sleep is switched off, "" while it is on */
} mf_diag_log_t;

void mf_diag_log_init(mf_diag_log_t *l);
void mf_diag_log_enable(mf_diag_log_t *l, bool enabled, bool clips);
void mf_diag_log_clear(mf_diag_log_t *l);
/* A boot: bumps the counter and writes the boot record with the reset cause. */
void mf_diag_log_boot(mf_diag_log_t *l, uint32_t t_s, const char *reset);
/* One detector frame (mf_vad_out_t and the detector's onset counter). */
void mf_diag_log_frame(mf_diag_log_t *l, bool voiced, bool active, bool rejected_band, uint32_t onset_cnt, float floor_db);
/* The sleeping microphone's totals since it started (core/mf_micsleep.h): time asleep, wakes after which the detector heard speech, wakes after
 * which it did not, wakes at once (the WAKE pin was high within a second of arming: sound while arming, or a stuck pin), and why sleep is off
 * ("" when it is on). The next minute record carries the change since the last one as `sleep_s`, `wk_sp`, `wk_no`, `wk_fast` and, when sleep is
 * off, `ms_off` (the totals of false wakes are wk_no plus wk_fast). A board that never calls this has none of them. */
void mf_diag_log_sleep(mf_diag_log_t *l, uint64_t asleep_ms, uint32_t wakes_speech, uint32_t wakes_empty, uint32_t wakes_fast, const char *off_why);
/* The end of a minute: writes the `min` record and starts the next minute's counters. */
void mf_diag_log_minute(mf_diag_log_t *l, uint32_t t_s, int mv, int pct, bool charging, uint32_t stall_ms, const char *adv);
void mf_diag_log_conn(mf_diag_log_t *l, uint32_t t_s, bool up, uint32_t dur_s);
void mf_diag_log_xfer(mf_diag_log_t *l, uint32_t t_s, uint32_t bytes, uint32_t ms, uint32_t retries);
/* 0 when stored, -EPERM when clips are not switched on (nothing is stored then), -E2BIG for a clip over MF_DIAG_CLIP_MAX. */
int mf_diag_log_clip(mf_diag_log_t *l, uint32_t t_s, const char *why, uint32_t ms, const uint8_t *data, size_t len);
/* The whole log as a dump (header, the records, END). */
void mf_diag_log_dump(const mf_diag_log_t *l, mf_diag_out_t *o, const mf_diag_hdr_t *h);

/* Saved across a reboot in a window of the card the ring never uses: two slots of MF_DIAG_SNAP_SECTORS each, the newer valid one wins. */
#define MF_DIAG_SNAP_SECTORS 40u
#define MF_DIAG_WINDOW_SECTORS (2u * MF_DIAG_SNAP_SECTORS)
int mf_diag_log_save(const mf_diag_log_t *l, const mf_storage_t *hw, uint64_t base);
/* 0 loaded, -ENOENT when no valid slot is there (the log stays empty). */
int mf_diag_log_load(mf_diag_log_t *l, const mf_storage_t *hw, uint64_t base);

#endif /* MF_DIAG_H */
