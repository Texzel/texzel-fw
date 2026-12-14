#include "mf_store.h"

#include <errno.h>
#include <string.h>

#include "mf_crc32.h"

#define HDR_MAGIC 0x32474E52u   /* "RNG2" */
#define CUR_MAGIC 0x5543464Du   /* "MFCU" */
#define SEG_MAGIC 0x4753464Du   /* "MFSG" */
#define V1_MAGIC 0x474E524Fu    /* "ORNG", the version 1 header */
#define V1_SEG_MAGIC 0x47535247u
#define FORMAT_VERSION 2u

#define HDR_LEN 104u            /* the crc follows */
#define CUR_LEN 80u
#define ENT_LEN 156u
#define MEMO_SLOTS 256u
#define DEFAULT_MEMO_BYTES (4u * 1024u * 1024u)
#define DEFAULT_SLOT_BYTES (1024u * 1024u)
#define MIN_AMBIENT_SLOTS 64u
#define MIN_DATA_SECTORS 128u

/* ---------------------------------------------------------------- little endian by hand */

static void p32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
}

static void p64(uint8_t *b, uint64_t v)
{
    p32(b, (uint32_t)v);
    p32(b + 4, (uint32_t)(v >> 32));
}

static uint32_t g32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static uint64_t g64(const uint8_t *b)
{
    return (uint64_t)g32(b) | ((uint64_t)g32(b + 4) << 32);
}

/* ---------------------------------------------------------------- notes */

static void note(mf_store_t *s, uint8_t kind, uint8_t pct, uint32_t rec, uint32_t seq, uint64_t from, uint64_t to)
{
    mf_note_t n = {.kind = kind, .used_pct = pct, .rec = rec, .seq = seq, .from_mono_ms = from, .to_mono_ms = to};
    uint8_t at = (uint8_t)((s->note_head + s->note_count) % 16);

    if (s->note_count == 16) {
        s->note_head = (uint8_t)((s->note_head + 1) % 16);  /* the oldest goes */
        at = (uint8_t)((s->note_head + 15) % 16);
    } else {
        s->note_count++;
    }
    s->notes[at] = n;
}

bool mf_store_take_note(mf_store_t *s, mf_note_t *out)
{
    if (!s->note_count) {
        return false;
    }
    *out = s->notes[s->note_head];
    s->note_head = (uint8_t)((s->note_head + 1) % 16);
    s->note_count--;
    return true;
}

/* ---------------------------------------------------------------- card access */

static void abandon(mf_store_t *s, mf_store_state_t st, uint8_t kind)
{
    /* The open segments stay as they are on the card (flag OPEN); the next mount closes them at the last synced cursor. */
    if (s->state == MF_STORE_OK) {
        s->gap_from = s->now_ms;
        note(s, kind, 0, 0, 0, 0, 0);
    }
    s->state = st;
    s->mounted = false;
    for (unsigned i = 0; i < MF_LANES; i++) {
        s->lane[i].open = false;
    }
}

/* Every card access comes through here: a card that was powered down is awake again (the port started it) and is not idle. */
static void touch(mf_store_t *s)
{
    if (s->asleep) {
        s->asleep = false;
        s->wakes++;
    }
    s->last_io_ms = s->now_ms;
}

static int io_read(mf_store_t *s, uint64_t sector, void *buf, uint32_t n)
{
    int r;

    touch(s);
    r = s->hw->read(s->hw->ctx, sector, buf, n);

    if (r < 0) {
        abandon(s, MF_STORE_IO_ERROR, MF_NOTE_IO_ERROR);
        return r;
    }
    return 0;
}

static int io_write(mf_store_t *s, uint64_t sector, const void *buf, uint32_t n)
{
    int r;

    touch(s);
    r = s->hw->write(s->hw->ctx, sector, buf, n);

    if (r < 0) {
        abandon(s, MF_STORE_IO_ERROR, MF_NOTE_IO_ERROR);
        return r;
    }
    return 0;
}

static int io_sync(mf_store_t *s)
{
    int r;

    touch(s);
    r = s->hw->sync(s->hw->ctx);

    if (r < 0) {
        abandon(s, MF_STORE_IO_ERROR, MF_NOTE_IO_ERROR);
        return r;
    }
    return 0;
}

/* ---------------------------------------------------------------- header, cursor, entries */

static int header_write(mf_store_t *s)
{
    uint8_t b[MF_SECTOR] = {0};

    p32(b, HDR_MAGIC);
    p32(b + 4, FORMAT_VERSION);
    p32(b + 8, MF_SECTOR);
    p32(b + 12, MF_CURSOR_SLOTS);
    p32(b + 16, s->format_gen);
    memcpy(b + 24, s->device_id, 16);
    for (unsigned i = 0; i < MF_LANES; i++) {
        uint8_t *l = b + 40 + 32 * i;
        p64(l, s->lane[i].table_start);
        p64(l + 8, s->lane[i].data_start);
        p64(l + 16, s->lane[i].data_bytes);
        p32(l + 24, s->lane[i].slots);
    }
    p32(b + HDR_LEN, mf_crc32(0, b, HDR_LEN));
    return io_write(s, 0, b, 1);
}

static int cursor_write(mf_store_t *s)
{
    uint8_t b[MF_SECTOR] = {0};

    s->cursor_seq++;
    p32(b, CUR_MAGIC);
    p32(b + 4, s->cursor_seq);
    p32(b + 8, s->format_gen);
    for (unsigned i = 0; i < MF_LANES; i++) {
        uint8_t *l = b + 16 + 32 * i;
        p64(l, s->lane[i].head_abs);
        p64(l + 8, s->lane[i].tail_abs);
        p64(l + 16, s->lane[i].slot_head);
        p64(l + 24, s->lane[i].slot_tail);
    }
    p32(b + CUR_LEN, mf_crc32(0, b, CUR_LEN));
    return io_write(s, 1 + (s->cursor_seq % MF_CURSOR_SLOTS), b, 1);
}

/* how a memo or an Ask was started, after the entry's own checksum (bytes 156 to 159). The older firmware never reads past it, so a card written by this one still mounts
 * after an update is reverted, and an entry written by the older one reads here as "none". The block has a mark and a check of its own. */
#define EXT_AT 160u
#define EXT_END 232u               /* the check is the byte here */
#define EXT_MARK 0xA7u

static uint8_t ext_check(const uint8_t *b)
{
    uint8_t c = 0x5C;

    for (uint32_t i = EXT_AT; i < EXT_END; i++) {
        c = (uint8_t)(c * 31u + b[i]);
    }
    return c;
}

static bool voice_empty(const mf_seg_voice_t *v)
{
    return v->press == 0 && v->nmarks == 0 && v->turn == 0 && v->action[0] == '\0' && v->thread_id[0] == '\0';
}

static void ext_encode(const mf_seg_voice_t *v, uint8_t b[MF_SECTOR])
{
    if (voice_empty(v)) {
        return;
    }
    b[EXT_AT] = EXT_MARK;
    b[EXT_AT + 1] = v->press;
    b[EXT_AT + 2] = v->nmarks;
    b[EXT_AT + 4] = (uint8_t)v->turn;
    b[EXT_AT + 5] = (uint8_t)(v->turn >> 8);
    memcpy(b + 168, v->action, MF_ACTION_MAX);
    memcpy(b + 184, v->thread_id, MF_THREAD_MAX);
    for (unsigned i = 0; i < MF_CUE_MARKS; i++) {
        p32(b + 200 + 8 * i, v->marks[i].at_ms);
        p32(b + 204 + 8 * i, v->marks[i].len_ms);
    }
    b[EXT_END] = ext_check(b);
}

static void ext_decode(const uint8_t b[MF_SECTOR], mf_seg_voice_t *v)
{
    memset(v, 0, sizeof(*v));
    if (b[EXT_AT] != EXT_MARK || b[EXT_END] != ext_check(b) || b[EXT_AT + 1] > MF_PRESS_HOLD || b[EXT_AT + 2] > MF_CUE_MARKS) {
        return;
    }
    v->press = b[EXT_AT + 1];
    v->nmarks = b[EXT_AT + 2];
    v->turn = (uint16_t)(b[EXT_AT + 4] | (b[EXT_AT + 5] << 8));
    memcpy(v->action, b + 168, MF_ACTION_MAX);
    memcpy(v->thread_id, b + 184, MF_THREAD_MAX);
    v->action[MF_ACTION_MAX - 1] = '\0';
    v->thread_id[MF_THREAD_MAX - 1] = '\0';
    for (unsigned i = 0; i < MF_CUE_MARKS; i++) {
        v->marks[i].at_ms = g32(b + 200 + 8 * i);
        v->marks[i].len_ms = g32(b + 204 + 8 * i);
    }
}

static void entry_encode(const mf_store_t *s, const mf_seg_t *g, uint32_t ver, uint8_t b[MF_SECTOR])
{
    memset(b, 0, MF_SECTOR);
    p32(b, SEG_MAGIC);
    p32(b + 4, ver);
    p32(b + 8, s->format_gen);
    p64(b + 16, g->slot);
    p32(b + 24, g->rec);
    p32(b + 28, g->seq);
    p64(b + 32, g->start_abs);
    p32(b + 40, g->length_bytes);
    p32(b + 44, g->length_ms);
    p32(b + 48, g->packets);
    p32(b + 52, g->context_for);
    p64(b + 56, g->start.clock_ms);
    p64(b + 64, g->start.mono_ms);
    p64(b + 72, g->pressed.clock_ms);
    p64(b + 80, g->pressed.mono_ms);
    p64(b + 88, g->released.clock_ms);
    p64(b + 96, g->released.mono_ms);
    p64(b + 104, g->wall_start_ms);
    p32(b + 112, g->span_start_ms);
    p32(b + 116, g->span_end_ms);
    b[120] = g->state;
    b[121] = g->klass;
    b[122] = g->lane;
    b[123] = g->flags;
    memcpy(b + 124, g->sha256, 32);
    p32(b + ENT_LEN, mf_crc32(0, b, ENT_LEN));
    ext_encode(&g->voice, b);
}

static bool entry_decode(const mf_store_t *s, const uint8_t b[MF_SECTOR], uint64_t slot, mf_seg_t *g, uint32_t *ver)
{
    if (g32(b) != SEG_MAGIC || g32(b + ENT_LEN) != mf_crc32(0, b, ENT_LEN) || g32(b + 8) != s->format_gen || g64(b + 16) != slot) {
        return false;
    }
    memset(g, 0, sizeof(*g));
    *ver = g32(b + 4);
    g->slot = slot;
    g->rec = g32(b + 24);
    g->seq = g32(b + 28);
    g->start_abs = g64(b + 32);
    g->length_bytes = g32(b + 40);
    g->length_ms = g32(b + 44);
    g->packets = g32(b + 48);
    g->context_for = g32(b + 52);
    g->start.clock_ms = g64(b + 56);
    g->start.mono_ms = g64(b + 64);
    g->pressed.clock_ms = g64(b + 72);
    g->pressed.mono_ms = g64(b + 80);
    g->released.clock_ms = g64(b + 88);
    g->released.mono_ms = g64(b + 96);
    g->wall_start_ms = g64(b + 104);
    g->span_start_ms = g32(b + 112);
    g->span_end_ms = g32(b + 116);
    g->state = b[120];
    g->klass = b[121];
    g->lane = b[122];
    g->flags = b[123];
    memcpy(g->sha256, b + 124, 32);
    ext_decode(b, &g->voice);
    return true;
}

static uint64_t entry_sector(const mf_lane_t *L, uint64_t slot, unsigned copy)
{
    return L->table_start + 2 * (slot % L->slots) + copy;
}

/* Load the newest valid copy of a slot's entry. 0, -ENOENT when neither copy is valid for this slot, or an I/O error. */
static int entry_load(mf_store_t *s, unsigned lane, uint64_t slot, mf_seg_t *g, uint32_t *ver)
{
    mf_seg_t best = {0}, cand;
    uint32_t bv = 0, v;
    bool have = false;
    uint8_t b[MF_SECTOR];

    for (unsigned c = 0; c < 2; c++) {
        int r = io_read(s, entry_sector(&s->lane[lane], slot, c), b, 1);

        if (r < 0) {
            return r;
        }
        if (entry_decode(s, b, slot, &cand, &v) && (!have || v > bv)) {
            best = cand;
            bv = v;
            have = true;
        }
    }
    if (!have) {
        return -ENOENT;
    }
    *g = best;
    if (ver) {
        *ver = bv;
    }
    return 0;
}

static int entry_store(mf_store_t *s, unsigned lane, const mf_seg_t *g, uint32_t ver)
{
    uint8_t b[MF_SECTOR];

    entry_encode(s, g, ver, b);
    return io_write(s, entry_sector(&s->lane[lane], g->slot, ver & 1u), b, 1);
}

/* ---------------------------------------------------------------- the lane's byte log */

static uint64_t lane_sector(const mf_lane_t *L, uint64_t abs)
{
    return L->data_start + (abs % L->data_bytes) / MF_SECTOR;
}

static int lane_flush_part(mf_store_t *s, mf_lane_t *L)
{
    int r = io_write(s, lane_sector(L, L->flushed_abs), L->part, 1);

    if (r < 0) {
        return r;
    }
    L->flushed_abs += MF_SECTOR;
    memset(L->part, 0, MF_SECTOR);
    return 0;
}

static int lane_put(mf_store_t *s, mf_lane_t *L, const uint8_t *data, size_t len)
{
    while (len) {
        size_t off = (size_t)(L->head_abs % MF_SECTOR);
        size_t n = MF_SECTOR - off < len ? MF_SECTOR - off : len;

        memcpy(L->part + off, data, n);
        L->head_abs += n;
        data += n;
        len -= n;
        if (L->head_abs % MF_SECTOR == 0) {
            int r = lane_flush_part(s, L);

            if (r < 0) {
                return r;
            }
        }
    }
    return 0;
}

/* Reload the partial sector the lane is filling, after a mount. */
static int lane_load_part(mf_store_t *s, mf_lane_t *L)
{
    L->flushed_abs = L->head_abs - L->head_abs % MF_SECTOR;
    memset(L->part, 0, MF_SECTOR);
    if (L->head_abs % MF_SECTOR) {
        uint8_t b[MF_SECTOR];
        int r = io_read(s, lane_sector(L, L->flushed_abs), b, 1);

        if (r < 0) {
            return r;
        }
        memcpy(L->part, b, (size_t)(L->head_abs % MF_SECTOR));
    }
    return 0;
}

/* Read from the card, not from the partial sector: callers use it only for closed segments or after a sync. */
static int lane_read(mf_store_t *s, const mf_lane_t *L, uint64_t abs, uint8_t *buf, uint32_t len)
{
    uint8_t b[MF_SECTOR];
    uint32_t done = 0;

    while (done < len) {
        uint64_t p = abs + done;
        uint32_t off = (uint32_t)(p % MF_SECTOR);
        uint32_t n = MF_SECTOR - off < len - done ? MF_SECTOR - off : len - done;
        int r;

        if (p >= L->flushed_abs && p < L->head_abs && L->head_abs > L->flushed_abs) {
            memcpy(buf + done, L->part + off, n);       /* still in the sector being filled */
        } else {
            r = io_read(s, lane_sector(L, p), b, 1);
            if (r < 0) {
                return r;
            }
            memcpy(buf + done, b + off, n);
        }
        done += n;
    }
    return 0;
}

static int do_sync(mf_store_t *s, bool final)
{
    int r;

    if (!s->mounted) {
        return -ENODEV;
    }
    for (unsigned i = 0; i < MF_LANES; i++) {
        mf_lane_t *L = &s->lane[i];

        if (L->head_abs % MF_SECTOR) {                  /* the partial sector goes out padded and stays staged */
            r = io_write(s, lane_sector(L, L->flushed_abs), L->part, 1);
            if (r < 0) {
                return r;
            }
        }
    }
    r = io_sync(s);                                     /* the bytes first ... */
    if (r < 0) {
        return r;
    }
    r = cursor_write(s);                                /* ... and only then the claim on them */
    if (r < 0) {
        return r;
    }
    return final ? io_sync(s) : 0;
}

int mf_store_sync(mf_store_t *s)
{
    return do_sync(s, false);
}

/* ---------------------------------------------------------------- setup */

void mf_store_init(mf_store_t *s, const mf_storage_t *hw, const char *device_id, const mf_store_cfg_t *cfg)
{
    memset(s, 0, sizeof(*s));
    s->hw = hw;
    strncpy(s->device_id, device_id, sizeof(s->device_id) - 1);
    if (cfg) {
        s->cfg = *cfg;
    }
    if (!s->cfg.memo_bytes) {
        s->cfg.memo_bytes = DEFAULT_MEMO_BYTES;
    }
    if (!s->cfg.slot_bytes) {
        s->cfg.slot_bytes = DEFAULT_SLOT_BYTES;
    }
    s->policy = (mf_store_policy_t){.warn_pct = 80, .full_pct = 95, .on_full = MF_ON_FULL_STOP};
    s->state = MF_STORE_NO_STORAGE;
}

void mf_store_set_policy(mf_store_t *s, const mf_store_policy_t *p)
{
    s->policy = *p;
}

void mf_store_tick(mf_store_t *s, uint64_t mono_ms)
{
    s->now_ms = mono_ms;
}

static bool all_same(const uint8_t *b, uint8_t v)
{
    for (unsigned i = 0; i < MF_SECTOR; i++) {
        if (b[i] != v) {
            return false;
        }
    }
    return true;
}

/* ---------------------------------------------------------------- format */

static int compute_geometry(mf_store_t *s)
{
    uint64_t total = s->sectors;
    uint64_t memo_sectors = s->cfg.memo_bytes / MF_SECTOR;
    uint64_t at = 1 + MF_CURSOR_SLOTS;
    mf_lane_t *m = &s->lane[MF_LANE_MEMO], *a = &s->lane[MF_LANE_AMBIENT];

    m->slots = MEMO_SLOTS;
    m->table_start = at;
    m->data_start = at + 2ull * MEMO_SLOTS;
    m->data_bytes = memo_sectors * MF_SECTOR;
    at = m->data_start + memo_sectors;
    if (at + MIN_AMBIENT_SLOTS * 2 + MIN_DATA_SECTORS >= total) {
        return -ENOSPC;
    }
    uint64_t rest = total - at;
    uint64_t per_slot = 2 + s->cfg.slot_bytes / MF_SECTOR;
    uint64_t slots = rest / per_slot;

    if (slots < MIN_AMBIENT_SLOTS) {
        slots = MIN_AMBIENT_SLOTS;
    }
    if (slots > 0xFFFFFFFFull) {
        slots = 0xFFFFFFFFull;
    }
    a->slots = (uint32_t)slots;
    a->table_start = at;
    a->data_start = at + 2 * slots;
    if (a->data_start + MIN_DATA_SECTORS > total) {
        return -ENOSPC;
    }
    a->data_bytes = (total - a->data_start) * MF_SECTOR;
    return 0;
}

static void lanes_reset(mf_store_t *s)
{
    for (unsigned i = 0; i < MF_LANES; i++) {
        mf_lane_t *L = &s->lane[i];

        L->head_abs = L->tail_abs = L->slot_head = L->slot_tail = L->flushed_abs = 0;
        L->open = false;
        L->counter = 0;
        memset(L->part, 0, MF_SECTOR);
    }
}

int mf_store_format(mf_store_t *s)
{
    uint8_t b[MF_SECTOR];
    uint32_t old_gen = 0;

    if (s->hw->present && !s->hw->present(s->hw->ctx)) {
        return -ENODEV;
    }
    s->sectors = s->hw->sector_count(s->hw->ctx);
    if (io_read(s, 0, b, 1) < 0) {
        return -EIO;
    }
    if (g32(b) == HDR_MAGIC && g32(b + HDR_LEN) == mf_crc32(0, b, HDR_LEN)) {
        old_gen = g32(b + 16);
    }
    s->format_gen = old_gen ? old_gen + 1 : ((uint32_t)s->now_ms ^ 0x9E3779B9u) | 1u;
    int r = compute_geometry(s);

    if (r < 0) {
        return r;
    }
    lanes_reset(s);
    s->cursor_seq = 0;
    s->lost = 0;
    s->warned = false;
    s->note_count = 0;                      /* a blank or foreign card warning, and anything about the old ring, is settled by the format */
    s->gap_from = 0;
    s->mounted = true;
    s->state = MF_STORE_OK;
    if ((r = header_write(s)) < 0 || (r = cursor_write(s)) < 0 || (r = io_sync(s)) < 0) {
        return r;
    }
    return 0;
}

/* ---------------------------------------------------------------- version 1 rings (the format of the current firmware) */

#define V1_TABLE_A 65u
#define V1_TABLE_B 73u
#define V1_TABLE_SECTORS 8u
#define V1_MAX_SEGS 168u
#define V1_FLAG_ACKED 1u

static bool v1_header_ok(const uint8_t *b)
{
    return g32(b) == V1_MAGIC && g32(b + 4) == 1u && g32(b + 32) == mf_crc32(0, b, 32);
}

/* The segments of the better table copy that nobody synced. */
int mf_store_v1_unsynced(mf_store_t *s)
{
    static uint8_t tab[V1_TABLE_SECTORS * MF_SECTOR];
    int best = -1;
    uint32_t best_seq = 0;
    int unsynced = 0;

    for (unsigned c = 0; c < 2; c++) {
        int r = io_read(s, c ? V1_TABLE_B : V1_TABLE_A, tab, V1_TABLE_SECTORS);

        if (r < 0) {
            return r;
        }
        uint32_t len = V1_TABLE_SECTORS * MF_SECTOR;

        if (g32(tab) == V1_SEG_MAGIC && g32(tab + len - 4) == mf_crc32(0, tab, len - 4) && g32(tab + 8) <= V1_MAX_SEGS &&
            (best < 0 || g32(tab + 4) > best_seq)) {
            best = (int)c;
            best_seq = g32(tab + 4);
            unsynced = 0;
            for (uint32_t i = 0; i < g32(tab + 8); i++) {
                if (!(g32(tab + 16 + 24 * i + 20) & V1_FLAG_ACKED)) {
                    unsynced++;
                }
            }
        }
    }
    return best < 0 ? -EIO : unsynced;
}

int mf_store_upgrade_v1(mf_store_t *s)
{
    int n = mf_store_v1_unsynced(s);

    if (n < 0) {
        return n;
    }
    if (n > 0) {
        return -EBUSY;         /* never wiped with unsynced audio */
    }
    return mf_store_format(s);
}

/* ---------------------------------------------------------------- mount and recovery */

/* Close a segment that was open when power died, up to the bytes the last cursor claims. */
static int recover_open(mf_store_t *s, unsigned lane, mf_seg_t *g, uint32_t ver)
{
    mf_lane_t *L = &s->lane[lane];
    uint64_t pos = g->start_abs;
    uint64_t end = L->head_abs > pos ? L->head_abs : pos;
    mf_sha256_t sha;
    uint32_t packets = 0;
    bool sealed = false;
    uint8_t hdr[MF_PACKET_HEADER];
    static uint8_t body[MF_MAX_PACKET];

    mf_sha256_init(&sha);
    while (end - pos >= MF_PACKET_HEADER) {
        int r = lane_read(s, L, pos, hdr, MF_PACKET_HEADER);
        uint32_t n = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8);

        if (r < 0) {
            return r;
        }
        if (n == 0 || n > MF_MAX_PACKET || end - pos < MF_PACKET_HEADER + n) {
            break;                          /* a packet cut short by the power loss */
        }
        if ((r = lane_read(s, L, pos + MF_PACKET_HEADER, body, n)) < 0) {
            return r;
        }
        mf_sha256_update(&sha, hdr, MF_PACKET_HEADER);
        mf_sha256_update(&sha, body, n);
        if (pos == g->start_abs && n >= 8 && memcmp(body, MF_SEAL_MAGIC, 4) == 0) {
            sealed = true;                  /* the header of a sealed segment is not audio */
            g->flags |= MF_SEGF_SEALED;
        } else if (sealed) {
            packets += n > 4 ? body[4] : 0; /* a block says how many 20 ms packets it holds */
        } else {
            packets++;
        }
        pos += MF_PACKET_HEADER + n;
    }
    g->flags = (uint8_t)((g->flags & ~MF_SEGF_OPEN) | MF_SEGF_RECOVERED);
    g->packets = packets;
    g->length_ms = packets * MF_PACKET_MS;
    g->length_bytes = (uint32_t)(pos - g->start_abs);
    mf_sha256_final(&sha, g->sha256);
    if (!packets) {
        g->flags |= MF_SEGF_DROPPED;
        g->state = MF_SEG_CONFIRMED;
    }
    L->head_abs = pos;                      /* anything after the last whole packet is not claimed */
    return entry_store(s, lane, g, ver + 1);
}

mf_mount_t mf_store_mount(mf_store_t *s)
{
    uint8_t b[MF_SECTOR];
    bool repaired = false;

    s->mounted = false;
    if (s->hw->present && !s->hw->present(s->hw->ctx)) {
        s->state = MF_STORE_NO_STORAGE;
        return MF_MOUNT_NO_CARD;
    }
    touch(s);
    s->sectors = s->hw->sector_count(s->hw->ctx);
    if (s->hw->read(s->hw->ctx, 0, b, 1) < 0) {
        s->state = MF_STORE_IO_ERROR;
        return MF_MOUNT_IO;
    }
    if (all_same(b, 0) || all_same(b, 0xFF)) {
        s->state = MF_STORE_BLANK;
        note(s, MF_NOTE_BLANK, 0, 0, 0, 0, 0);
        return MF_MOUNT_BLANK;
    }
    if (v1_header_ok(b)) {
        s->state = MF_STORE_FOREIGN;        /* waits for the sync of what is on it, then the upgrade */
        return MF_MOUNT_V1;
    }
    if (g32(b) != HDR_MAGIC || g32(b + 4) != FORMAT_VERSION || g32(b + HDR_LEN) != mf_crc32(0, b, HDR_LEN) ||
        memcmp(b + 24, s->device_id, 16) != 0) {
        s->state = MF_STORE_FOREIGN;
        note(s, MF_NOTE_FOREIGN, 0, 0, 0, 0, 0);
        return MF_MOUNT_FOREIGN;
    }
    s->format_gen = g32(b + 16);
    for (unsigned i = 0; i < MF_LANES; i++) {
        const uint8_t *l = b + 40 + 32 * i;
        mf_lane_t *L = &s->lane[i];

        L->table_start = g64(l);
        L->data_start = g64(l + 8);
        L->data_bytes = g64(l + 16);
        L->slots = g32(l + 24);
        if (!L->slots || !L->data_bytes || L->data_bytes % MF_SECTOR || L->data_start + L->data_bytes / MF_SECTOR > s->sectors) {
            s->state = MF_STORE_FOREIGN;
            return MF_MOUNT_FOREIGN;
        }
    }
    lanes_reset(s);
    s->cursor_seq = 0;
    /* the newest valid cursor; a torn one fails its crc and an older slot answers */
    uint32_t best = 0;

    for (uint32_t i = 0; i < MF_CURSOR_SLOTS; i++) {
        if (s->hw->read(s->hw->ctx, 1 + i, b, 1) < 0) {
            s->state = MF_STORE_IO_ERROR;
            return MF_MOUNT_IO;
        }
        if (g32(b) == CUR_MAGIC && g32(b + CUR_LEN) == mf_crc32(0, b, CUR_LEN) && g32(b + 8) == s->format_gen && g32(b + 4) >= best) {
            best = g32(b + 4);
            for (unsigned k = 0; k < MF_LANES; k++) {
                const uint8_t *l = b + 16 + 32 * k;

                s->lane[k].head_abs = g64(l);
                s->lane[k].tail_abs = g64(l + 8);
                s->lane[k].slot_head = g64(l + 16);
                s->lane[k].slot_tail = g64(l + 24);
            }
        }
    }
    s->cursor_seq = best;
    s->mounted = true;
    s->state = MF_STORE_OK;
    for (unsigned k = 0; k < MF_LANES; k++) {
        mf_lane_t *L = &s->lane[k];
        mf_seg_t g;
        uint32_t ver;
        int r = 0;

        /* entries written after the cursor was: adopt every valid one */
        while (L->slot_head - L->slot_tail < L->slots && (r = entry_load(s, k, L->slot_head, &g, &ver)) == 0) {
            L->slot_head++;
        }
        if (r < 0 && r != -ENOENT) {
            s->mounted = false;
            return MF_MOUNT_IO;
        }
        /* A closed entry is written after the audio it covers was synced, so it is the better witness: if the cursor that claimed the
         * audio was the write that got lost, the head moves up to the entry's end. Otherwise the next segment would overwrite it. */
        if (L->slot_head > L->slot_tail && entry_load(s, k, L->slot_head - 1, &g, &ver) == 0 && !(g.flags & MF_SEGF_OPEN) &&
            g.start_abs + g.length_bytes > L->head_abs) {
            L->head_abs = g.start_abs + g.length_bytes;
        }
        if ((r = lane_load_part(s, L)) < 0) {
            s->mounted = false;
            return MF_MOUNT_IO;
        }
        /* an open segment is the newest entry, if any */
        if (L->slot_head > L->slot_tail && entry_load(s, k, L->slot_head - 1, &g, &ver) == 0 && (g.flags & MF_SEGF_OPEN)) {
            if (recover_open(s, k, &g, ver) < 0 || lane_load_part(s, L) < 0) {
                s->mounted = false;
                return MF_MOUNT_IO;
            }
            repaired = true;
        }
    }
    if (repaired && do_sync(s, true) < 0) {
        return MF_MOUNT_IO;
    }
    if (s->gap_from) {
        note(s, MF_NOTE_GAP, 0, 0, 0, s->gap_from, s->now_ms);
        s->gap_from = 0;
    }
    return MF_MOUNT_OK;
}

mf_store_state_t mf_store_poll_card(mf_store_t *s)
{
    if (s->hw->present && !s->hw->present(s->hw->ctx)) {
        if (s->state != MF_STORE_NO_STORAGE) {
            abandon(s, MF_STORE_NO_STORAGE, MF_NOTE_NO_STORAGE);
        }
        s->mount_fails = 0;                 /* the card is out: the one that goes in is tried at once */
        s->mount_retry_ms = 0;
        return s->state;
    }
    if (s->state == MF_STORE_NO_STORAGE || s->state == MF_STORE_IO_ERROR) {
        uint64_t from = s->gap_from;

        /* The SD rule of Omi commit cb00122c2: a card that is there and does not mount is tried again after 1 s, then 2, 4, 8 and so
         * on up to 60 s, not at every poll. Each try powers the card up and reads it. */
        if (s->mount_fails > 0 && s->now_ms < s->mount_retry_ms) {
            return s->state;
        }
        switch (mf_store_mount(s)) {
        case MF_MOUNT_OK:
            s->mount_fails = 0;
            s->mount_retry_ms = 0;
            break;
        case MF_MOUNT_NO_CARD:
        case MF_MOUNT_IO: {
            uint32_t wait = MF_MOUNT_RETRY_MIN_MS << (s->mount_fails < 6 ? s->mount_fails : 6);

            if (wait > MF_MOUNT_RETRY_MAX_MS) {
                wait = MF_MOUNT_RETRY_MAX_MS;
            }
            if (s->mount_fails < 255) {
                s->mount_fails++;
            }
            s->mount_retry_ms = s->now_ms + wait;
            s->gap_from = from;
            break;
        }
        default:
            s->gap_from = from;     /* a blank, foreign or old card: nothing is written until the owner confirms */
            s->mount_fails = 0;     /* it answered: nothing to retry */
            s->mount_retry_ms = 0;
            break;
        }
    }
    return s->state;
}

int mf_store_sleep_if_idle(mf_store_t *s, uint32_t idle_ms)
{
    if (!s->hw->power || !s->mounted || s->state != MF_STORE_OK || s->asleep) {
        return 0;
    }
    for (unsigned i = 0; i < MF_LANES; i++) {
        if (s->lane[i].open) {
            return 0;                       /* audio is being written: the card is in use */
        }
    }
    if (s->now_ms < s->last_io_ms + idle_ms) {
        return 0;
    }
    if (io_sync(s) < 0) {                   /* what the core claims is on the card before its supply goes */
        return 0;
    }
    if (s->hw->power(s->hw->ctx, false) != 0) {
        return 0;
    }
    s->asleep = true;
    s->sleeps++;
    return 1;
}

bool mf_store_asleep(const mf_store_t *s)
{
    return s->asleep;
}

int mf_store_wake(mf_store_t *s)
{
    int r;

    if (!s->asleep) {
        return 0;
    }
    r = s->hw->power ? s->hw->power(s->hw->ctx, true) : 0;
    if (r == 0) {
        touch(s);                           /* awake, and not idle: the idle clock starts again */
    }
    return r;
}

/* ---------------------------------------------------------------- space and the deletion chain */

static uint64_t lane_used(const mf_lane_t *L)
{
    return L->head_abs - L->tail_abs;
}

/* Advance the tail over leading segments whose audio may go (confirmed, or dropped). Returns bytes freed or an error. */
static int64_t advance_tail(mf_store_t *s, unsigned lane)
{
    mf_lane_t *L = &s->lane[lane];
    int64_t freed = 0;

    while (L->slot_tail < L->slot_head) {
        mf_seg_t g;
        int r = entry_load(s, lane, L->slot_tail, &g, NULL);

        if (r < 0) {
            return r == -ENOENT ? freed : r;
        }
        if ((g.flags & MF_SEGF_OPEN) || !(g.state == MF_SEG_CONFIRMED || (g.flags & MF_SEGF_DROPPED))) {
            break;
        }
        uint64_t end = g.start_abs + g.length_bytes;

        freed += (int64_t)(end - L->tail_abs);
        L->tail_abs = end;
        L->slot_tail++;
    }
    return freed;
}

static int pct_of(const mf_lane_t *L)
{
    return (int)(lane_used(L) * 100 / L->data_bytes);
}

static void check_warn(mf_store_t *s)
{
    int pct = pct_of(&s->lane[MF_LANE_AMBIENT]);

    if (pct >= s->policy.warn_pct && !s->warned) {
        s->warned = true;
        note(s, MF_NOTE_WARN, (uint8_t)pct, 0, 0, 0, 0);
    } else if (pct < s->policy.warn_pct) {
        s->warned = false;
    }
}

/* Make `need` bytes of room in a lane, in the owner's order. 0 or -ENOSPC. Unconfirmed audio is never lost silently. */
static int make_room(mf_store_t *s, unsigned lane, uint64_t need)
{
    mf_lane_t *L = &s->lane[lane];
    uint64_t limit = lane == MF_LANE_AMBIENT ? L->data_bytes * s->policy.full_pct / 100 : L->data_bytes;
    int64_t r;

    if (lane_used(L) + need <= limit) {
        if (lane == MF_LANE_AMBIENT && s->state == MF_STORE_FULL) {
            s->state = MF_STORE_OK;
        }
        return 0;
    }
    if ((r = advance_tail(s, lane)) < 0) {
        return (int)r;
    }
    while (lane_used(L) + need > limit) {
        mf_seg_t g;
        uint32_t ver;
        int e = L->slot_tail < L->slot_head ? entry_load(s, lane, L->slot_tail, &g, &ver) : -ENOENT;

        if (e < 0 || (g.flags & MF_SEGF_OPEN)) {
            break;
        }
        bool overwrite = lane == MF_LANE_MEMO || s->policy.on_full == MF_ON_FULL_OVERWRITE_CONFIRMED;

        if (!overwrite) {
            break;
        }
        if (g.state == MF_SEG_NEW && lane == MF_LANE_MEMO) {
            break;                          /* a memo that no relay has is never overwritten */
        }
        if (g.state == MF_SEG_NEW) {
            s->lost++;                      /* the last resort: unconfirmed audio goes, and the owner is told exactly which */
            note(s, MF_NOTE_LOST, 0, g.rec, g.seq, 0, 0);
        }
        /* the emergency order: a sent segment is on a relay, so it may go; oldest first */
        g.flags |= MF_SEGF_DROPPED;
        if ((e = entry_store(s, lane, &g, ver + 1)) < 0 || (r = advance_tail(s, lane)) < 0) {
            return e < 0 ? e : (int)r;
        }
    }
    if (lane_used(L) + need <= limit) {
        if (lane == MF_LANE_AMBIENT && s->state == MF_STORE_FULL) {
            s->state = MF_STORE_OK;
        }
        return 0;
    }
    if (lane == MF_LANE_AMBIENT && s->state == MF_STORE_OK) {
        s->state = MF_STORE_FULL;
        note(s, MF_NOTE_FULL, (uint8_t)pct_of(L), 0, 0, 0, 0);
    }
    return -ENOSPC;
}

int64_t mf_store_reclaim(mf_store_t *s)
{
    int64_t freed = 0;

    if (!s->mounted) {
        return -ENODEV;
    }
    if (io_sync(s) < 0) {
        return -EIO;
    }
    for (unsigned i = 0; i < MF_LANES; i++) {
        int64_t r = advance_tail(s, i);

        if (r < 0) {
            return r;
        }
        freed += r;
    }
    if (freed) {
        int r = do_sync(s, true);

        if (r < 0) {
            return r;
        }
        if (s->state == MF_STORE_FULL && pct_of(&s->lane[MF_LANE_AMBIENT]) < s->policy.full_pct) {
            s->state = MF_STORE_OK;
        }
        check_warn(s);
    }
    return freed;
}

/* ---------------------------------------------------------------- writing a segment */

static int put_record(mf_store_t *s, uint8_t lane, const uint8_t *data, uint16_t len);

int mf_store_begin(mf_store_t *s, uint8_t lane, mf_seg_t *seg)
{
    if (lane >= MF_LANES) {
        return -EINVAL;
    }
    if (!s->mounted) {
        return s->state == MF_STORE_IO_ERROR ? -EIO : -ENODEV;
    }
    mf_lane_t *L = &s->lane[lane];

    if (L->open) {
        return -EBUSY;
    }
    if (lane == MF_LANE_AMBIENT && s->state == MF_STORE_FULL && make_room(s, lane, MF_PACKET_HEADER + 1) < 0) {
        return -ENOSPC;
    }
    if (L->slot_head - L->slot_tail >= L->slots) {
        int64_t r = advance_tail(s, lane);

        if (r < 0) {
            return (int)r;
        }
        if (L->slot_head - L->slot_tail >= L->slots) {
            return -ENOSPC;                 /* the table is full of segments nobody confirmed */
        }
    }
    seg->lane = lane;
    seg->state = MF_SEG_NEW;
    seg->flags = MF_SEGF_OPEN;
    seg->slot = L->slot_head;
    seg->start_abs = L->head_abs;
    seg->packets = seg->length_ms = seg->length_bytes = 0;
    memset(seg->sha256, 0, 32);
    L->cur = *seg;
    L->cur_ver = 1;
    int r = entry_store(s, lane, &L->cur, L->cur_ver);

    if (r < 0) {
        return r;
    }
    L->slot_head++;
    L->open = true;
    L->counter = 0;
    L->sealed = false;
    mf_sha256_init(&L->sha);
    if (s->sec && mf_sec_enrolled(s->sec)) {                       /* enrolled: sealed, or not at all (no device key means no segment) */
        uint8_t head[MF_SEAL_HEADER_MAX];
        int n = mf_seal_begin(&L->seal, s->sec, seg->rec, seg->seq, head, sizeof(head));

        if (n > 0) {
            L->sealed = true;
            L->cur.flags |= MF_SEGF_SEALED;
            r = put_record(s, lane, head, (uint16_t)n);
        } else {
            r = n < 0 ? n : -EIO;
        }
        if (r < 0) {
            /* no keys, or no room for the header: the segment is not opened, and nothing is written unsealed in its place (a recorder that is enrolled never
             * writes plain audio) */
            mf_seal_wipe(&L->seal);
            L->sealed = false;
            L->cur.flags = (uint8_t)((L->cur.flags & ~MF_SEGF_OPEN) | MF_SEGF_DROPPED);
            L->cur.state = MF_SEG_CONFIRMED;
            L->open = false;
            (void)entry_store(s, lane, &L->cur, L->cur_ver + 1);
            return r;
        }
        seg->flags = L->cur.flags;
    }
    return 0;
}

void mf_store_set_sec(mf_store_t *s, mf_sec_t *sec)
{
    s->sec = sec;
}

/* One record of the open segment: the 4 byte header, then the bytes. For a plain segment a record is one 20 ms packet; for a sealed one it is the
 * header of the wrapped keys or one sealed block. The segment's hash and length count exactly these bytes. */
static int put_record(mf_store_t *s, uint8_t lane, const uint8_t *data, uint16_t len)
{
    mf_lane_t *L = &s->lane[lane];
    uint8_t hdr[MF_PACKET_HEADER];
    uint64_t need = MF_PACKET_HEADER + len;
    int r = make_room(s, lane, need);

    if (r < 0) {
        return r;
    }
    hdr[0] = (uint8_t)len;
    hdr[1] = (uint8_t)(len >> 8);
    hdr[2] = (uint8_t)L->counter;
    hdr[3] = (uint8_t)(L->counter >> 8);
    L->counter++;
    if ((r = lane_put(s, L, hdr, MF_PACKET_HEADER)) < 0 || (r = lane_put(s, L, data, len)) < 0) {
        return r;
    }
    mf_sha256_update(&L->sha, hdr, MF_PACKET_HEADER);
    mf_sha256_update(&L->sha, data, len);
    L->cur.length_bytes += (uint32_t)need;
    if (lane == MF_LANE_AMBIENT) {
        check_warn(s);
    }
    return 0;
}

int mf_store_append(mf_store_t *s, uint8_t lane, const uint8_t *packet, uint16_t len)
{
    if (lane >= MF_LANES || !len || len > MF_MAX_PACKET) {
        return -EINVAL;
    }
    mf_lane_t *L = &s->lane[lane];

    if (!s->mounted) {
        return s->state == MF_STORE_IO_ERROR ? -EIO : -ENODEV;
    }
    if (!L->open) {
        return -EINVAL;
    }
    int r;

    if (L->sealed) {
        r = mf_seal_add(&L->seal, s->sec, packet, len);   /* a block is written when the next packet does not fit it */
        if (r > 0) {
            r = put_record(s, lane, L->seal.out, (uint16_t)r);
        }
        if (r < 0) {
            return r;
        }
        L->cur.packets++;
        return 0;
    }
    if ((r = put_record(s, lane, packet, len)) < 0) {
        return r;
    }
    L->cur.packets++;
    return 0;
}

int mf_store_close(mf_store_t *s, uint8_t lane, const mf_close_t *info, mf_seg_t *out)
{
    if (lane >= MF_LANES || !s->lane[lane].open) {
        return -EINVAL;
    }
    mf_lane_t *L = &s->lane[lane];
    mf_seg_t *g = &L->cur;
    int r;

    if (L->sealed) {
        /* the last block carries the final flag, so the server can tell a whole segment from one that was cut. If it does not fit, the segment closes
         * without it, as after a power loss, and the keys are gone all the same. */
        r = g->packets ? mf_seal_finish(&L->seal, s->sec) : 0;
        if (r > 0) {
            (void)put_record(s, lane, L->seal.out, (uint16_t)r);
        }
        mf_seal_wipe(&L->seal);
        L->sealed = false;
    }
    r = do_sync(s, false);                              /* the audio and a cursor that claims it, before the entry says "closed" */
    if (r < 0) {
        return r;
    }
    g->flags &= (uint8_t)~MF_SEGF_OPEN;
    g->length_ms = g->packets * MF_PACKET_MS;
    mf_sha256_final(&L->sha, g->sha256);
    if (info) {
        if (info->has_memo) {
            g->flags |= MF_SEGF_HAS_MEMO;
            g->pressed = info->pressed;
            g->released = info->released;
        }
        if (info->has_span) {
            g->flags |= MF_SEGF_HAS_SPAN;
            g->span_start_ms = info->span_start_ms;
            g->span_end_ms = info->span_end_ms;
        }
        if (info->has_anchor) {
            g->flags |= MF_SEGF_HAS_ANCHOR;
            g->wall_start_ms = info->wall_start_ms;
        }
        g->voice = info->voice;
    }
    if (!g->packets) {                                  /* nothing was written: the entry is dropped and reclaimed later */
        g->flags |= MF_SEGF_DROPPED;
        g->state = MF_SEG_CONFIRMED;
    }
    if ((r = entry_store(s, lane, g, L->cur_ver + 1)) < 0 || (r = io_sync(s)) < 0) {
        return r;
    }
    L->open = false;
    if (out) {
        *out = *g;
    }
    return 0;
}

int mf_store_discard(mf_store_t *s, uint8_t lane)
{
    if (lane >= MF_LANES || !s->lane[lane].open) {
        return -EINVAL;
    }
    mf_lane_t *L = &s->lane[lane];
    mf_seg_t *g = &L->cur;

    g->flags = (uint8_t)((g->flags & ~MF_SEGF_OPEN) | MF_SEGF_DROPPED);
    g->state = MF_SEG_CONFIRMED;                        /* nothing waits for a relay; the space goes with the next reclaim */
    g->length_ms = g->packets * MF_PACKET_MS;
    mf_seal_wipe(&L->seal);
    L->sealed = false;
    L->open = false;
    return entry_store(s, lane, g, L->cur_ver + 1);
}

/* ---------------------------------------------------------------- reading and states */

int mf_store_find(mf_store_t *s, uint32_t rec, uint32_t seq, mf_seg_t *out)
{
    if (!s->mounted) {
        return -ENODEV;
    }
    for (unsigned k = 0; k < MF_LANES; k++) {
        mf_lane_t *L = &s->lane[k];

        for (uint64_t slot = L->slot_head; slot > L->slot_tail; slot--) {      /* newest first: what is asked for is usually recent */
            mf_seg_t g;
            int r = entry_load(s, k, slot - 1, &g, NULL);

            if (r < 0 && r != -ENOENT) {
                return r;
            }
            if (r == 0 && g.rec == rec && g.seq == seq) {
                if ((g.flags & MF_SEGF_OPEN) && L->open && L->cur.slot == g.slot) {
                    g = L->cur;
                }
                *out = g;
                return 0;
            }
        }
    }
    return -ENOENT;
}

int mf_store_scan(mf_store_t *s, int (*fn)(const mf_seg_t *g, void *ctx), void *ctx)
{
    if (!s->mounted) {
        return -ENODEV;
    }
    for (unsigned k = 0; k < MF_LANES; k++) {
        for (uint64_t slot = s->lane[k].slot_tail; slot < s->lane[k].slot_head; slot++) {
            mf_seg_t g;
            int r = entry_load(s, k, slot, &g, NULL);

            if (r < 0 && r != -ENOENT) {
                return r;
            }
            if (r == 0 && fn(&g, ctx)) {
                return 0;
            }
        }
    }
    return 0;
}

int mf_store_list(mf_store_t *s, mf_seg_t *out, int max)
{
    int n = 0;
    uint64_t at[MF_LANES];

    if (!s->mounted) {
        return -ENODEV;
    }
    for (unsigned k = 0; k < MF_LANES; k++) {
        at[k] = s->lane[k].slot_tail;
    }
    for (;;) {                                           /* a merge of the two lanes by start time */
        int pick = -1;
        mf_seg_t cand[MF_LANES];

        for (unsigned k = 0; k < MF_LANES; k++) {
            while (at[k] < s->lane[k].slot_head) {
                int r = entry_load(s, k, at[k], &cand[k], NULL);

                if (r == 0) {
                    break;
                }
                if (r != -ENOENT) {
                    return r;
                }
                at[k]++;
            }
            if (at[k] < s->lane[k].slot_head && (pick < 0 || cand[k].start.mono_ms < cand[pick].start.mono_ms)) {
                pick = (int)k;
            }
        }
        if (pick < 0 || n >= max) {
            break;
        }
        out[n++] = cand[pick];
        at[pick]++;
    }
    return n;
}

/* Overwrite `len` bytes of a lane with zeros, whole segment bytes that are already on the card or still in the sector being filled. */
static int lane_zero(mf_store_t *s, mf_lane_t *L, uint64_t abs, uint32_t len)
{
    uint8_t b[MF_SECTOR];

    while (len) {
        uint32_t off = (uint32_t)(abs % MF_SECTOR);
        uint32_t n = MF_SECTOR - off < len ? MF_SECTOR - off : len;
        int r;

        if (abs >= L->flushed_abs && abs < L->flushed_abs + MF_SECTOR && L->head_abs > L->flushed_abs) {
            memset(L->part + off, 0, n);                 /* the sector is still staged: it reaches the card when it fills, and a padded copy may be there already */
        }
        if ((r = io_read(s, lane_sector(L, abs), b, 1)) < 0) {
            return r;
        }
        memset(b + off, 0, n);
        if ((r = io_write(s, lane_sector(L, abs), b, 1)) < 0) {
            return r;
        }
        abs += n;
        len -= n;
    }
    return 0;
}

/* The server confirmed the segment: the recorder erases the wrapped keys in its header (the S and V wraps, docs/sec10-protocol.md section 4.1). Whatever leaks later, a key of the
 * server or of an old phone opens nothing that is still on the card. The header keeps its magic, ids and key ids. The audio blocks stay until the ring reuses them: they are
 * sealed and nothing on the recorder opens them. */
static int erase_wraps(mf_store_t *s, const mf_seg_t *g)
{
    mf_lane_t *L = &s->lane[g->lane];
    uint8_t head[MF_PACKET_HEADER + 8];
    uint32_t len, wraps;
    int r;

    if (!(g->flags & MF_SEGF_SEALED) || (g->flags & MF_SEGF_DROPPED) || g->length_bytes < sizeof(head)) {
        return 0;
    }
    if ((r = lane_read(s, L, g->start_abs, head, sizeof(head))) < 0) {
        return r;
    }
    len = (uint32_t)head[0] | ((uint32_t)head[1] << 8);
    if (memcmp(head + MF_PACKET_HEADER, MF_SEAL_MAGIC, 4) != 0 || head[MF_PACKET_HEADER + 7] == 0) {
        return 0;                                        /* not a header of ours: nothing to erase */
    }
    wraps = 28u + head[MF_PACKET_HEADER + 7];            /* the context: magic, version, suite, flags, id length, id, rec, seq and the three key ids */
    if (len <= wraps || len > MF_MAX_PACKET) {
        return 0;
    }
    return lane_zero(s, L, g->start_abs + MF_PACKET_HEADER + wraps, len - wraps);
}

int mf_store_set_state(mf_store_t *s, uint32_t rec, uint32_t seq, mf_seg_state_t state)
{
    mf_seg_t g;
    uint32_t ver;
    int r = mf_store_find(s, rec, seq, &g);

    if (r < 0) {
        return r;
    }
    if (g.flags & MF_SEGF_OPEN) {
        return -EBUSY;
    }
    if (state < g.state) {
        return -EINVAL;                                  /* never backwards */
    }
    if (state == g.state) {
        return 0;
    }
    if (state == MF_SEG_CONFIRMED && (r = erase_wraps(s, &g)) < 0) {
        return r;                                        /* the confirmation does not count until the keys are gone: the server asks again */
    }
    if ((r = entry_load(s, g.lane, g.slot, &g, &ver)) < 0) {
        return r;
    }
    g.state = (uint8_t)state;
    return entry_store(s, g.lane, &g, ver + 1);
}

int mf_store_set_class(mf_store_t *s, uint32_t rec, uint32_t seq, mf_class_t klass, uint32_t context_for)
{
    mf_seg_t g;
    uint32_t ver;
    int r = mf_store_find(s, rec, seq, &g);

    if (r < 0) {
        return r;
    }
    if (g.flags & MF_SEGF_OPEN) {
        return -EBUSY;
    }
    if ((r = entry_load(s, g.lane, g.slot, &g, &ver)) < 0) {
        return r;
    }
    g.klass = (uint8_t)klass;
    g.context_for = context_for;
    return entry_store(s, g.lane, &g, ver + 1);
}

int mf_store_read(mf_store_t *s, uint32_t rec, uint32_t seq, uint32_t off, uint8_t *buf, uint32_t len)
{
    mf_seg_t g;
    int r = mf_store_find(s, rec, seq, &g);

    if (r < 0) {
        return r;
    }
    if (g.flags & MF_SEGF_OPEN) {
        return -EBUSY;
    }
    if (g.flags & MF_SEGF_DROPPED) {
        return -ENODATA;
    }
    if (off >= g.length_bytes) {
        return 0;
    }
    if (len > g.length_bytes - off) {
        len = g.length_bytes - off;
    }
    r = lane_read(s, &s->lane[g.lane], g.start_abs + off, buf, len);
    return r < 0 ? r : (int)len;
}

int mf_store_verify(mf_store_t *s, uint32_t rec, uint32_t seq)
{
    mf_seg_t g;
    mf_sha256_t sha;
    uint8_t chunk[256], digest[32];
    int r = mf_store_find(s, rec, seq, &g);

    if (r < 0) {
        return r;
    }
    mf_sha256_init(&sha);
    for (uint32_t off = 0; off < g.length_bytes;) {
        int n = mf_store_read(s, rec, seq, off, chunk, sizeof(chunk));

        if (n <= 0) {
            return n < 0 ? n : -EIO;
        }
        mf_sha256_update(&sha, chunk, (size_t)n);
        off += (uint32_t)n;
    }
    mf_sha256_final(&sha, digest);
    return memcmp(digest, g.sha256, 32) == 0 ? 0 : -EBADMSG;
}

void mf_store_stats(mf_store_t *s, mf_store_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->state = (uint8_t)s->state;
    out->lost = s->lost;
    out->worst_io_stall_ms = s->stall_ms;
    if (s->sectors) {
        out->total_bytes = s->sectors * MF_SECTOR;
    }
    if (!s->mounted) {
        return;
    }
    out->used_bytes = lane_used(&s->lane[MF_LANE_AMBIENT]);
    out->used_pct = (uint8_t)pct_of(&s->lane[MF_LANE_AMBIENT]);
    for (unsigned k = 0; k < MF_LANES; k++) {
        for (uint64_t slot = s->lane[k].slot_tail; slot < s->lane[k].slot_head; slot++) {
            mf_seg_t g;

            if (entry_load(s, k, slot, &g, NULL) == 0 && g.state != MF_SEG_CONFIRMED && !(g.flags & MF_SEGF_DROPPED)) {
                out->unconfirmed++;
            }
        }
    }
}
