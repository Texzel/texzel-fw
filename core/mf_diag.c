#include "mf_diag.h"

#include <errno.h>
#include <string.h>

#include "mf_crc32.h"

/* ---------------------------------------------------------------- numbers and strings, written by hand (no printf of floats, no 64 bit printf) */

static size_t fmt_u64(char *out, uint64_t v)
{
    char tmp[21];
    size_t n = 0, i = 0;

    do {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n) {
        out[i++] = tmp[--n];
    }
    return i;
}

static void put_text(mf_dl_t *d, const char *s, size_t n)
{
    if (d->err || d->len + n + 3 > d->cap) {      /* room for the closing brace, newline and terminator */
        d->err = true;
        return;
    }
    memcpy(d->buf + d->len, s, n);
    d->len += n;
}

static void put_cstr(mf_dl_t *d, const char *s)
{
    put_text(d, s, strlen(s));
}

static void put_quoted(mf_dl_t *d, const char *s)
{
    put_text(d, "\"", 1);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;

        if (c == '"' || c == '\\') {
            put_text(d, "\\", 1);
            put_text(d, s, 1);
        } else if (c < 0x20u) {
            put_text(d, " ", 1);
        } else {
            put_text(d, s, 1);
        }
    }
    put_text(d, "\"", 1);
}

static void put_key(mf_dl_t *d, const char *key)
{
    put_text(d, ",", 1);
    put_quoted(d, key);
    put_text(d, ":", 1);
}

void mf_dl_init(mf_dl_t *d, char *buf, size_t cap, const char *kind)
{
    d->buf = buf;
    d->cap = cap;
    d->len = 0;
    d->err = false;
    put_cstr(d, "{\"k\":");
    put_quoted(d, kind);
}

void mf_dl_str(mf_dl_t *d, const char *key, const char *val)
{
    put_key(d, key);
    put_quoted(d, val ? val : "");
}

void mf_dl_int(mf_dl_t *d, const char *key, int64_t val)
{
    char t[24];
    size_t n = 0;

    put_key(d, key);
    if (val < 0) {
        t[n++] = '-';
        n += fmt_u64(t + n, (uint64_t)(-(val + 1)) + 1u);
    } else {
        n += fmt_u64(t, (uint64_t)val);
    }
    put_text(d, t, n);
}

void mf_dl_fix(mf_dl_t *d, const char *key, int64_t milli)
{
    char t[32];
    size_t n = 0;
    uint64_t a = milli < 0 ? (uint64_t)(-(milli + 1)) + 1u : (uint64_t)milli;
    unsigned frac = (unsigned)(a % 1000u);

    put_key(d, key);
    if (milli < 0) {
        t[n++] = '-';
    }
    n += fmt_u64(t + n, a / 1000u);
    if (frac) {
        t[n++] = '.';
        t[n++] = (char)('0' + frac / 100u);
        t[n++] = (char)('0' + frac / 10u % 10u);
        t[n++] = (char)('0' + frac % 10u);
        while (t[n - 1] == '0') {
            n--;
        }
    }
    put_text(d, t, n);
}

void mf_dl_bool(mf_dl_t *d, const char *key, bool val)
{
    put_key(d, key);
    put_cstr(d, val ? "true" : "false");
}

void mf_dl_null(mf_dl_t *d, const char *key)
{
    put_key(d, key);
    put_cstr(d, "null");
}

void mf_dl_raw(mf_dl_t *d, const char *key, const char *json)
{
    put_key(d, key);
    put_cstr(d, json);
}

int mf_dl_done(mf_dl_t *d)
{
    if (d->err || d->len + 3 > d->cap) {
        return -1;
    }
    d->buf[d->len++] = '}';
    d->buf[d->len++] = '\n';
    d->buf[d->len] = '\0';
    return (int)d->len;
}

/* ---------------------------------------------------------------- the dump */

void mf_diag_out_init(mf_diag_out_t *o, void (*put)(void *ctx, const char *s, size_t n), void *ctx)
{
    o->put = put;
    o->ctx = ctx;
    o->crc = 0;
    o->lines = 0;
}

void mf_diag_begin(mf_diag_out_t *o)
{
    static const char s[] = "MFDIAG-BEGIN 1\n";

    o->crc = 0;
    o->lines = 0;
    o->put(o->ctx, s, sizeof(s) - 1);
}

void mf_diag_end(mf_diag_out_t *o)
{
    static const char hex[] = "0123456789abcdef";
    char t[64] = "MFDIAG-END crc=";
    size_t n = strlen(t);

    for (int i = 7; i >= 0; i--) {
        t[n++] = hex[(o->crc >> (4 * i)) & 0xFu];
    }
    memcpy(t + n, " lines=", 7);
    n += 7;
    n += fmt_u64(t + n, o->lines);
    t[n++] = '\n';
    o->put(o->ctx, t, n);
}

void mf_diag_line(mf_diag_out_t *o, const char *line, size_t len)
{
    o->crc = mf_crc32(o->crc, line, len);
    o->lines++;
    o->put(o->ctx, line, len);
}

/* ---------------------------------------------------------------- statistics */

void mf_stat_calc(uint32_t *v, uint32_t n, mf_stat_t *out)
{
    uint64_t sum = 0;
    uint32_t i;

    memset(out, 0, sizeof(*out));
    if (n == 0) {
        return;
    }
    for (uint32_t gap = n / 2; gap > 0; gap /= 2) {             /* shell sort: no recursion, no allocation */
        for (i = gap; i < n; i++) {
            uint32_t x = v[i], j = i;

            while (j >= gap && v[j - gap] > x) {
                v[j] = v[j - gap];
                j -= gap;
            }
            v[j] = x;
        }
    }
    for (i = 0; i < n; i++) {
        sum += v[i];
    }
    out->n = n;
    out->min = v[0];
    out->max = v[n - 1];
    out->med = (uint32_t)(((uint64_t)v[(n - 1) / 2] + v[n / 2]) / 2u);
    out->p95 = v[(uint32_t)(((uint64_t)n * 95u + 99u) / 100u) - 1u];
    out->mean_milli = sum * 1000u / n;
}

/* ---------------------------------------------------------------- records */

static int emit(mf_diag_out_t *o, mf_dl_t *d)
{
    int n = mf_dl_done(d);

    if (n > 0) {
        mf_diag_line(o, d->buf, (size_t)n);
    }
    return n;
}

int mf_diag_caps_json(const mf_capability_t *cap, char *buf, size_t cap_len)
{
    static const char member[] = "\"device_id\":\"\",";
    mf_capability_t c = *cap;
    char *at;
    int n;

    c.device_id[0] = '\0';
    n = mf_capability_json(&c, buf, (int)cap_len);
    if (n < 0) {
        return n;
    }
    at = strstr(buf, member);
    if (at) {
        memmove(at, at + sizeof(member) - 1, strlen(at + sizeof(member) - 1) + 1u);
        n -= (int)sizeof(member) - 1;
    }
    return n;
}

int mf_diag_hdr(mf_diag_out_t *o, const mf_diag_hdr_t *h)
{
    char buf[MF_DIAG_LINE];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "hdr");
    mf_dl_int(&d, "fmt", MF_DIAG_FORMAT);
    mf_dl_str(&d, "mode", h->mode);
    mf_dl_str(&d, "fw", h->fw);
    mf_dl_str(&d, "model", h->model);
    mf_dl_str(&d, "board", h->board);
    mf_dl_str(&d, "mcu", h->mcu);
    mf_dl_str(&d, "encoder", h->encoder);
    mf_dl_bool(&d, "sim", h->sim);
    mf_dl_bool(&d, "clips", h->clips);
    mf_dl_int(&d, "scale", h->scale);
    mf_dl_str(&d, "reset", h->reset);
    mf_dl_raw(&d, "caps", h->caps_json ? h->caps_json : "{}");
    return emit(o, &d);
}

int mf_diag_metric(mf_diag_out_t *o, const char *name, const char *unit, int64_t milli, uint32_t n)
{
    char buf[256];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "metric");
    mf_dl_str(&d, "name", name);
    mf_dl_str(&d, "u", unit);
    mf_dl_fix(&d, "v", milli);
    mf_dl_int(&d, "n", n);
    return emit(o, &d);
}

int mf_diag_stat(mf_diag_out_t *o, const char *name, const char *unit, const mf_stat_t *s)
{
    char buf[320];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "stat");
    mf_dl_str(&d, "name", name);
    mf_dl_str(&d, "u", unit);
    mf_dl_int(&d, "n", s->n);
    mf_dl_int(&d, "min", s->min);
    mf_dl_int(&d, "med", s->med);
    mf_dl_int(&d, "p95", s->p95);
    mf_dl_int(&d, "max", s->max);
    mf_dl_fix(&d, "mean", (int64_t)s->mean_milli);
    return emit(o, &d);
}

int mf_diag_skip(mf_diag_out_t *o, const char *name, const char *why)
{
    char buf[256];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "skip");
    mf_dl_str(&d, "name", name);
    mf_dl_str(&d, "why", why);
    return emit(o, &d);
}

int mf_diag_note(mf_diag_out_t *o, const char *text)
{
    char buf[256];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "note");
    mf_dl_str(&d, "text", text);
    return emit(o, &d);
}

static void opt_int(mf_dl_t *d, const char *key, int64_t v)
{
    if (v < 0) {
        mf_dl_null(d, key);
    } else {
        mf_dl_int(d, key, v);
    }
}

int mf_diag_phase(mf_diag_out_t *o, const char *name, uint32_t ms, int mv0, int mv1, int pct0, int pct1, int32_t ua)
{
    char buf[256];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "phase");
    mf_dl_str(&d, "name", name);
    mf_dl_int(&d, "ms", ms);
    opt_int(&d, "mv0", mv0);
    opt_int(&d, "mv1", mv1);
    opt_int(&d, "pct0", pct0);
    opt_int(&d, "pct1", pct1);
    if (ua < 0) {
        mf_dl_null(&d, "ma");
    } else {
        mf_dl_fix(&d, "ma", ua);                  /* microamps are milliamps in thousandths */
    }
    return emit(o, &d);
}

int mf_diag_done(mf_diag_out_t *o, uint32_t ms, uint32_t phases, uint32_t skipped)
{
    char buf[128];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "done");
    mf_dl_int(&d, "ms", ms);
    mf_dl_int(&d, "phases", phases);
    mf_dl_int(&d, "skipped", skipped);
    return emit(o, &d);
}

/* ---------------------------------------------------------------- the logging mode */

void mf_diag_log_init(mf_diag_log_t *l)
{
    memset(l, 0, sizeof(*l));
}

void mf_diag_log_clear(mf_diag_log_t *l)
{
    l->len = 0;
    l->lines = 0;
}

void mf_diag_log_enable(mf_diag_log_t *l, bool enabled, bool clips)
{
    l->enabled = enabled;
    l->clips = enabled && clips;                  /* clips never run without logging, and never by default */
}

static void append(mf_diag_log_t *l, const char *line, size_t len)
{
    if (!l->enabled || len == 0 || len > MF_DIAG_RING) {
        return;
    }
    while (l->len + len > MF_DIAG_RING) {         /* drop the oldest records until the new one fits */
        char *nl = memchr(l->ring, '\n', l->len);
        size_t cut = nl ? (size_t)(nl - l->ring) + 1u : l->len;

        memmove(l->ring, l->ring + cut, l->len - cut);
        l->len -= (uint32_t)cut;
        if (l->lines) {
            l->lines--;
        }
    }
    memcpy(l->ring + l->len, line, len);
    l->len += (uint32_t)len;
    l->lines++;
}

static void log_emit(mf_diag_log_t *l, mf_dl_t *d)
{
    int n = mf_dl_done(d);

    if (n > 0) {
        append(l, d->buf, (size_t)n);
    }
}

void mf_diag_log_boot(mf_diag_log_t *l, uint32_t t_s, const char *reset)
{
    char buf[160];
    mf_dl_t d;

    l->boot++;
    mf_dl_init(&d, buf, sizeof(buf), "boot");
    mf_dl_int(&d, "b", l->boot);
    mf_dl_int(&d, "t", t_s);
    mf_dl_str(&d, "reset", reset);
    log_emit(l, &d);
}

void mf_diag_log_frame(mf_diag_log_t *l, bool voiced, bool active, bool rejected_band, uint32_t onset_cnt, float floor_db)
{
    l->frames++;
    l->voiced += voiced;
    l->hang += active && !voiced;
    l->trig += active && !l->active_prev;
    l->rej_band += rejected_band;
    if (!active && !l->active_prev && l->onset_prev > 0 && onset_cnt == 0) {
        l->rej_short++;                            /* sound that began to count toward a recording and faded before it was enough */
    }
    l->onset_prev = onset_cnt;
    l->active_prev = active;
    l->floor_db = floor_db;
}

void mf_diag_log_sleep(mf_diag_log_t *l, uint64_t asleep_ms, uint32_t wakes_speech, uint32_t wakes_empty, uint32_t wakes_fast, const char *off_why)
{
    l->sl_on = true;
    l->sl_ms = asleep_ms;
    l->sl_sp = wakes_speech;
    l->sl_no = wakes_empty;
    l->sl_fast = wakes_fast;
    memset(l->sl_off, 0, sizeof(l->sl_off));
    if (off_why) {
        strncpy(l->sl_off, off_why, sizeof(l->sl_off) - 1u);
    }
}

void mf_diag_log_minute(mf_diag_log_t *l, uint32_t t_s, int mv, int pct, bool charging, uint32_t stall_ms, const char *adv)
{
    char buf[384];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "min");
    mf_dl_int(&d, "b", l->boot);
    mf_dl_int(&d, "t", t_s);
    mf_dl_int(&d, "mv", mv < 0 ? 0 : mv);
    mf_dl_int(&d, "pct", pct < 0 ? 0 : pct);
    mf_dl_int(&d, "chg", charging ? 1 : 0);
    mf_dl_fix(&d, "floor", (int64_t)(l->floor_db * 1000.0f - (l->floor_db < 0 ? 0.5f : -0.5f)));
    mf_dl_int(&d, "frames", l->frames);
    mf_dl_int(&d, "voiced", l->voiced);
    mf_dl_int(&d, "trig", l->trig);
    mf_dl_int(&d, "hang", l->hang);
    mf_dl_int(&d, "rej_band", l->rej_band);
    mf_dl_int(&d, "rej_short", l->rej_short);
    mf_dl_int(&d, "stall_ms", stall_ms);
    mf_dl_str(&d, "adv", adv);
    if (l->sl_on) {
        uint64_t whole_s = (l->sl_ms - l->sl_prev_ms) / 1000u;

        mf_dl_int(&d, "sleep_s", (int64_t)whole_s);
        mf_dl_int(&d, "wk_sp", l->sl_sp - l->sl_prev_sp);
        mf_dl_int(&d, "wk_no", l->sl_no - l->sl_prev_no);
        mf_dl_int(&d, "wk_fast", l->sl_fast - l->sl_prev_fast);
        if (l->sl_off[0]) {
            mf_dl_str(&d, "ms_off", l->sl_off);
        }
        l->sl_prev_ms += whole_s * 1000u;                 /* the part of a second stays for the next minute: nothing is lost in the rounding */
        l->sl_prev_sp = l->sl_sp;
        l->sl_prev_no = l->sl_no;
        l->sl_prev_fast = l->sl_fast;
    }
    log_emit(l, &d);
    l->frames = l->voiced = l->trig = l->hang = l->rej_band = l->rej_short = 0;
}

void mf_diag_log_conn(mf_diag_log_t *l, uint32_t t_s, bool up, uint32_t dur_s)
{
    char buf[160];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "conn");
    mf_dl_int(&d, "b", l->boot);
    mf_dl_int(&d, "t", t_s);
    mf_dl_str(&d, "ev", up ? "up" : "down");
    if (!up) {
        mf_dl_int(&d, "dur_s", dur_s);
    }
    log_emit(l, &d);
}

void mf_diag_log_xfer(mf_diag_log_t *l, uint32_t t_s, uint32_t bytes, uint32_t ms, uint32_t retries)
{
    char buf[200];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "xfer");
    mf_dl_int(&d, "b", l->boot);
    mf_dl_int(&d, "t", t_s);
    mf_dl_int(&d, "bytes", bytes);
    mf_dl_int(&d, "ms", ms);
    mf_dl_int(&d, "retries", retries);
    log_emit(l, &d);
}

static size_t base64(const uint8_t *in, size_t n, char *out)
{
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;

    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0u) | (i + 2 < n ? in[i + 2] : 0u);

        out[o++] = tab[v >> 18];
        out[o++] = tab[(v >> 12) & 63u];
        out[o++] = i + 1 < n ? tab[(v >> 6) & 63u] : '=';
        out[o++] = i + 2 < n ? tab[v & 63u] : '=';
    }
    out[o] = '\0';
    return o;
}

int mf_diag_log_clip(mf_diag_log_t *l, uint32_t t_s, const char *why, uint32_t ms, const uint8_t *data, size_t len)
{
    static char line[MF_DIAG_CLIP_LINE];
    static char b64[((MF_DIAG_CLIP_MAX + 2u) / 3u) * 4u + 1u];
    mf_dl_t d;

    if (!l->enabled || !l->clips) {
        return -EPERM;                             /* the only door audio has into a log is closed unless the owner opened it */
    }
    if (len == 0 || len > MF_DIAG_CLIP_MAX) {
        return -E2BIG;
    }
    base64(data, len, b64);
    mf_dl_init(&d, line, sizeof(line), "clip");
    mf_dl_int(&d, "b", l->boot);
    mf_dl_int(&d, "t", t_s);
    mf_dl_str(&d, "why", why);
    mf_dl_str(&d, "fmt", "opus16");
    mf_dl_int(&d, "ms", ms);
    mf_dl_str(&d, "b64", b64);
    log_emit(l, &d);
    return 0;
}

void mf_diag_log_dump(const mf_diag_log_t *l, mf_diag_out_t *o, const mf_diag_hdr_t *h)
{
    uint32_t pos = 0;

    mf_diag_begin(o);
    mf_diag_hdr(o, h);
    while (pos < l->len) {
        const char *nl = memchr(l->ring + pos, '\n', l->len - pos);
        size_t n = nl ? (size_t)(nl - (l->ring + pos)) + 1u : l->len - pos;

        mf_diag_line(o, l->ring + pos, n);
        pos += (uint32_t)n;
    }
    mf_diag_end(o);
}

/* ---------------------------------------------------------------- saved across a reboot */

#define SNAP_MAGIC 0x4744464Du            /* "MFDG" little endian */
#define SNAP_HDR 24u                     /* magic, seq, len, crc, boot, flags */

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

/* The header of a slot, or seq 0 when it holds no valid snapshot. */
static uint32_t slot_seq(const mf_diag_log_t *l, const mf_storage_t *hw, uint64_t base, uint32_t *len_out, uint32_t *boot, uint8_t *flags)
{
    uint8_t sec[MF_SECTOR];
    uint32_t len, crc, seq;
    (void)l;

    if (hw->read(hw->ctx, base, sec, 1) != 0 || get32(sec) != SNAP_MAGIC) {
        return 0;
    }
    seq = get32(sec + 4);
    len = get32(sec + 8);
    crc = get32(sec + 12);
    if (len > MF_DIAG_RING) {
        return 0;
    }
    {   /* the CRC covers boot, flags and the text, which span up to 40 sectors: check them a sector at a time */
        uint32_t c = mf_crc32(0, sec + 16, 8), done = 0;
        uint32_t first = MF_SECTOR - SNAP_HDR;

        if (len <= first) {
            c = mf_crc32(c, sec + SNAP_HDR, len);
        } else {
            c = mf_crc32(c, sec + SNAP_HDR, first);
            done = first;
            for (uint32_t s = 1; done < len; s++) {
                uint32_t n = len - done < MF_SECTOR ? len - done : MF_SECTOR;
                uint8_t sec2[MF_SECTOR];

                if (hw->read(hw->ctx, base + s, sec2, 1) != 0) {
                    return 0;
                }
                c = mf_crc32(c, sec2, n);
                done += n;
            }
        }
        if (c != crc) {
            return 0;
        }
    }
    *len_out = len;
    *boot = get32(sec + 16);
    *flags = sec[20];
    return seq;
}

int mf_diag_log_save(const mf_diag_log_t *l, const mf_storage_t *hw, uint64_t base)
{
    uint32_t len0, len1, boot, s0, s1, seq;
    uint8_t flags, sec[MF_SECTOR];
    uint64_t at;
    uint32_t crc, pos = 0;

    s0 = slot_seq(l, hw, base, &len0, &boot, &flags);
    s1 = slot_seq(l, hw, base + MF_DIAG_SNAP_SECTORS, &len1, &boot, &flags);
    seq = (s0 > s1 ? s0 : s1) + 1u;
    at = s0 > s1 ? base + MF_DIAG_SNAP_SECTORS : base;       /* the older slot is the one to overwrite */
    {
        uint8_t tail[8];

        put32(tail, l->boot);
        tail[4] = (uint8_t)((l->enabled ? 1u : 0u) | (l->clips ? 2u : 0u));
        tail[5] = tail[6] = tail[7] = 0;
        crc = mf_crc32(mf_crc32(0, tail, 8), l->ring, l->len);
    }
    for (uint32_t s = 0; pos < l->len || s == 0; s++) {
        uint32_t room = s == 0 ? MF_SECTOR - SNAP_HDR : MF_SECTOR;
        uint32_t n = l->len - pos < room ? l->len - pos : room;
        uint8_t *dst = sec;

        memset(sec, 0, sizeof(sec));
        if (s == 0) {
            put32(sec, SNAP_MAGIC);
            put32(sec + 4, seq);
            put32(sec + 8, l->len);
            put32(sec + 12, crc);
            put32(sec + 16, l->boot);
            sec[20] = (uint8_t)((l->enabled ? 1u : 0u) | (l->clips ? 2u : 0u));
            dst = sec + SNAP_HDR;
        }
        memcpy(dst, l->ring + pos, n);
        pos += n;
        if (hw->write(hw->ctx, at + s, sec, 1) != 0) {
            return -EIO;
        }
        if (s + 1u >= MF_DIAG_SNAP_SECTORS) {
            break;
        }
    }
    return hw->sync ? hw->sync(hw->ctx) : 0;
}

int mf_diag_log_load(mf_diag_log_t *l, const mf_storage_t *hw, uint64_t base)
{
    uint32_t len[2] = {0, 0}, boot[2] = {0, 0}, seq[2];
    uint8_t flags[2] = {0, 0};
    uint64_t at;
    int pick;
    uint32_t pos = 0;

    seq[0] = slot_seq(l, hw, base, &len[0], &boot[0], &flags[0]);
    seq[1] = slot_seq(l, hw, base + MF_DIAG_SNAP_SECTORS, &len[1], &boot[1], &flags[1]);
    if (seq[0] == 0 && seq[1] == 0) {
        return -ENOENT;
    }
    pick = seq[1] > seq[0] ? 1 : 0;
    at = base + (pick ? MF_DIAG_SNAP_SECTORS : 0u);
    for (uint32_t s = 0; pos < len[pick]; s++) {
        uint8_t sec[MF_SECTOR];
        uint32_t skip = s == 0 ? SNAP_HDR : 0u;
        uint32_t n = len[pick] - pos < MF_SECTOR - skip ? len[pick] - pos : MF_SECTOR - skip;

        if (hw->read(hw->ctx, at + s, sec, 1) != 0) {
            return -EIO;
        }
        memcpy(l->ring + pos, sec + skip, n);
        pos += n;
    }
    l->len = len[pick];
    l->lines = 0;
    for (uint32_t i = 0; i < l->len; i++) {
        l->lines += l->ring[i] == '\n';
    }
    l->boot = boot[pick];
    l->enabled = (flags[pick] & 1u) != 0;
    l->clips = (flags[pick] & 2u) != 0;
    return 0;
}
