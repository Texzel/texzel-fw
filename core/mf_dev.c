#include "mf_dev.h"

#include <errno.h>
#include <string.h>

#include "mf_settings.h"

#define CAP_MEMO 8
#define CAP_CTX 16
#define CAP_NORM (MF_DEV_PULL - CAP_MEMO - CAP_CTX)

/* ---------------------------------------------------------------- send order */

static bool eligible(const mf_seg_t *g)
{
    return g->state == MF_SEG_NEW && !(g->flags & (MF_SEGF_OPEN | MF_SEGF_DROPPED));
}

static bool before(const mf_seg_t *a, const mf_seg_t *b)
{
    return a->start.mono_ms < b->start.mono_ms || (a->start.mono_ms == b->start.mono_ms && a->seq < b->seq);
}

/* insertion sort of indexes by start time, oldest first or newest first; the groups are small */
static void sort_idx(const mf_seg_t *segs, int *idx, int n, bool newest_first)
{
    for (int i = 1; i < n; i++) {
        int v = idx[i], j = i - 1;

        while (j >= 0 && (newest_first ? before(&segs[idx[j]], &segs[v]) : before(&segs[v], &segs[idx[j]]))) {
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = v;
    }
}

static bool backlog_allowed(const mf_policy_t *p, mf_pull_t reason, bool charging, bool burst_due)
{
    if (reason == MF_PULL_MANUAL) {
        return true;
    }
    switch (p->upload.mode) {
    case MF_UPLOAD_IMMEDIATE:
        return true;
    case MF_UPLOAD_CHARGING:
        return charging;
    case MF_UPLOAD_BURSTS:
        return reason == MF_PULL_BURST || (reason == MF_PULL_CONNECT && burst_due);
    default:
        return false;                       /* the owner taps Sync */
    }
}

int mf_send_order(const mf_seg_t *segs, int n, const mf_policy_t *p, mf_pull_t reason, bool charging, bool burst_due, int *order)
{
    int memo[MF_DEV_PULL], ctx[MF_DEV_PULL], norm[MF_DEV_PULL];
    int nm = 0, nc = 0, nn = 0, out = 0;

    for (int i = 0; i < n && i < MF_DEV_PULL; i++) {
        if (!eligible(&segs[i])) {
            continue;
        }
        if (segs[i].klass == MF_CLASS_INSTRUCTION) {
            memo[nm++] = i;
        } else if (segs[i].klass == MF_CLASS_CONTEXT) {
            ctx[nc++] = i;
        } else {
            norm[nn++] = i;
        }
    }
    sort_idx(segs, memo, nm, false);
    sort_idx(segs, ctx, nc, true);
    sort_idx(segs, norm, nn, false);
    /* a memo and its context ignore the upload policy; the backlog does not */
    for (int i = 0; i < nm; i++) {
        order[out++] = memo[i];
    }
    for (int i = 0; i < nc; i++) {
        order[out++] = ctx[i];
    }
    if (backlog_allowed(p, reason, charging, burst_due)) {
        for (int i = 0; i < nn; i++) {
            order[out++] = norm[i];
        }
    }
    return out;
}

typedef struct {
    mf_seg_t *out;
    int nm, nc, nn;
} gather_t;

static int gather_cb(const mf_seg_t *g, void *ctx)
{
    gather_t *a = ctx;

    if (!eligible(g)) {
        return 0;
    }
    if (g->klass == MF_CLASS_INSTRUCTION) {
        if (a->nm < CAP_MEMO) {
            a->out[a->nm++] = *g;
        }
    } else if (g->klass == MF_CLASS_CONTEXT) {
        mf_seg_t *base = a->out + CAP_MEMO;

        if (a->nc == CAP_CTX) {             /* keep the newest: what was just said is at the end */
            memmove(base, base + 1, (CAP_CTX - 1) * sizeof(*base));
            a->nc--;
        }
        base[a->nc++] = *g;
    } else if (a->nn < CAP_NORM) {
        a->out[CAP_MEMO + CAP_CTX + a->nn++] = *g;
    }
    return 0;
}

/* ---------------------------------------------------------------- state */

void mf_dev_init(mf_dev_t *d, mf_store_t *store, const mf_capability_t *cap, uint64_t now_ms)
{
    memset(d, 0, sizeof(*d));
    d->store = store;
    d->cap = *cap;
    mf_policy_default(&d->policy, 1);
    d->boot_ms = now_ms;
    d->offer_due_tag = -1;
    d->has_reset = true;                  /* power on counts: fast advertising for the first seconds */
    d->reset_ms = now_ms;
    d->battery_pct = 100;
    mf_store_set_policy(store, &d->policy.storage);
}

void mf_dev_set_kv(mf_dev_t *d, const mf_kv_t *kv)
{
    d->kv = kv && kv->read && kv->write ? kv : NULL;
}

int mf_dev_restore(mf_dev_t *d)
{
    uint8_t blob[MF_SETTINGS_MAX];
    mf_policy_t p;
    int n, r;

    if (!d->kv) {
        return -ENOENT;
    }
    n = d->kv->read(d->kv->ctx, blob, sizeof(blob));
    if (n < 0) {
        return n;
    }
    r = mf_settings_decode(blob, (size_t)n, &p);
    if (r == 0) {
        d->policy = p;
        mf_store_set_policy(d->store, &d->policy.storage);
    }
    return r;
}

static void persist(const mf_dev_t *d, const mf_policy_t *p)
{
    uint8_t blob[MF_SETTINGS_MAX];
    int n;

    if (!d->kv) {
        return;
    }
    n = mf_settings_encode(p, blob, sizeof(blob));
    if (n > 0) {
        (void)d->kv->write(d->kv->ctx, blob, (size_t)n);      /* a failed write leaves the old rules; the policy is in force either way */
    }
}

void mf_dev_reset_event(mf_dev_t *d, uint64_t now_ms)
{
    d->has_reset = true;
    d->reset_ms = now_ms;
}

void mf_dev_set_charging(mf_dev_t *d, bool on, uint64_t now_ms)
{
    if (on && !d->charging) {
        mf_dev_reset_event(d, now_ms);
        mf_store_reclaim(d->store);         /* the batched delete, while the battery is not the cost */
    }
    d->charging = on;
}

static void adopt(mf_dev_t *d, const mf_policy_t *p)
{
    d->policy = *p;
    mf_store_set_policy(d->store, &d->policy.storage);
}

void mf_dev_recording_started(mf_dev_t *d)
{
    d->recording = true;
    if (d->has_next) {
        adopt(d, &d->next_policy);
        d->has_next = false;
    }
}

void mf_dev_memo_closed(mf_dev_t *d, const mf_seg_t *memo, uint64_t now_ms)
{
    if (!d->memo_pending) {
        d->memo_pending = true;
        d->press_ms = memo->released.mono_ms ? memo->released.mono_ms : now_ms;
    }
    if (d->held_by[0]) {
        d->has_ready = true;
        d->pending_ready_rec = memo->rec;
        d->pending_ready_seq = memo->seq;
    }
}

mf_adv_t mf_dev_adv(const mf_dev_t *d, uint64_t now_ms)
{
    int64_t since_relay = (int64_t)((now_ms - (d->seen_relay ? d->last_relay_ms : d->boot_ms)) / 1000);
    int64_t since_reset = d->has_reset ? (int64_t)((now_ms - d->reset_ms) / 1000) : -1;
    int64_t since_press = d->memo_pending ? (int64_t)((now_ms - d->press_ms) / 1000) : -1;

    if (d->held_by[0]) {
        return (mf_adv_t){MF_ADV_HELD, 0};
    }
    return mf_adv_at(&d->policy, since_relay, since_reset, since_press);
}

/* ---------------------------------------------------------------- status and connect */

typedef struct {
    uint32_t memos, ctx, normal;
    bool has_oldest;
    mf_stamp_t oldest;
} count_t;

static int count_cb(const mf_seg_t *g, void *ctx)
{
    count_t *c = ctx;

    if (!eligible(g)) {
        return 0;
    }
    if (g->klass == MF_CLASS_INSTRUCTION) {
        c->memos++;
        if (!c->has_oldest || g->released.mono_ms < c->oldest.mono_ms) {
            c->oldest = g->released;
            c->has_oldest = true;
        }
    } else if (g->klass == MF_CLASS_CONTEXT) {
        c->ctx++;
    } else {
        c->normal++;
    }
    return 0;
}

int mf_dev_holder_index(const mf_dev_t *d)
{
    if (!d->held_by[0]) {
        return -1;
    }
    for (int i = 0; i < d->nrelays; i++) {
        if (!strcmp(d->relays[i], d->held_by)) {
            return i;
        }
    }
    return d->nrelays;                      /* a relay that is not in the order ranks below every relay that is */
}

int mf_dev_adv_mfg(mf_dev_t *d, uint8_t *out)
{
    count_t c = {0};
    mf_store_stats_t st;

    mf_store_scan(d->store, count_cb, &c);
    mf_store_stats(d->store, &st);
    int len = mf_adv_mfg(mf_dev_holder_index(d), c.memos, c.ctx, c.normal, st.used_pct >= d->policy.storage.warn_pct, out);

    if (d->capturing) {
        out[6] = MF_ADV_RANK_CAPTURING;            /* an action is being captured: a relay that sees this connects at once */
    }
    return len;
}

int mf_dev_status(mf_dev_t *d, uint64_t now_ms, char *buf, int cap)
{
    mf_status_t s;
    count_t c = {0};

    memset(&s, 0, sizeof(s));
    s.at = (mf_stamp_t){.clock_ms = (uint64_t)((int64_t)now_ms + d->clock_offset_ms), .mono_ms = now_ms};
    s.battery_pct = d->battery_pct;
    s.charging = d->charging;
    mf_store_stats(d->store, &s.storage);
    mf_store_scan(d->store, count_cb, &c);
    s.pending_instruction = c.memos;
    s.pending_context = c.ctx;
    s.has_oldest = c.has_oldest;
    s.oldest_instruction_at = c.oldest;
    s.adv_phase = mf_dev_adv(d, now_ms).phase;
    s.recording = d->recording;
    s.policy_version = d->policy.version;
    if (d->capture.active) {
        s.capture = true;
        s.capture_rec = d->capture.rec;
        s.capture_max_s = d->capture.max_s;
        s.capture_elapsed_s = (uint32_t)((now_ms - d->capture.start_ms) / 1000u);
    }
    return mf_status_json(d->cap.device_id, &s, buf, cap);
}

int mf_dev_connect(mf_dev_t *d, const char *relay_id, uint64_t now_ms, char *cap_json, int cap_cap, char *status_json, int status_cap)
{
    bool known = false;

    strncpy(d->held_by, relay_id, MF_RELAY_ID - 1);
    d->held_by[MF_RELAY_ID - 1] = 0;
    d->seen_relay = true;
    d->last_relay_ms = now_ms;
    for (int i = 0; i < d->nrelays; i++) {
        known = known || !strcmp(d->relays[i], d->held_by);
    }
    if (!known && d->nrelays < MF_MAX_RELAYS) {
        strcpy(d->relays[d->nrelays++], d->held_by);
    }
    if (mf_capability_json(&d->cap, cap_json, cap_cap) < 0) {
        return -ENOSPC;
    }
    return mf_dev_status(d, now_ms, status_json, status_cap) < 0 ? -ENOSPC : 0;
}

void mf_dev_disconnect(mf_dev_t *d, uint64_t now_ms)
{
    mf_xfer_cancel(&d->xfer);               /* the relay resumes from the last chunk it verified */
    d->capture_note.pending = false;        /* a commanded capture goes on recording to the card (core/mf_rec.h); the status says so at the next connection */
    d->held_by[0] = 0;
    d->seen_relay = true;
    d->last_relay_ms = now_ms;
}

/* ---------------------------------------------------------------- pull */

/* What the device would offer for `reason`, in send order, with no side effect. Returns the count (at most MF_DEV_PULL) and whether the
 * upload policy let the backlog through. */
static int ordered(mf_dev_t *d, mf_pull_t reason, uint64_t now_ms, uint32_t start, mf_seg_t *out, int max, uint32_t *total, bool *allowed, int due_in, bool *due_out)
{
    gather_t g = {.out = d->cand};
    mf_seg_t packed[MF_DEV_PULL];
    int order[MF_DEV_PULL], n = 0;
    bool due = due_in >= 0 ? due_in != 0 : (!d->pulled_once || now_ms - d->last_pull_ms >= (uint64_t)d->policy.upload.burst_minutes * 60000u);

    *due_out = due;
    /* the three groups sit in fixed slots of cand; close the gaps so mf_send_order sees one list */
    mf_store_scan(d->store, gather_cb, &g);
    memcpy(packed, d->cand, g.nm * sizeof(*packed));
    memcpy(packed + g.nm, d->cand + CAP_MEMO, g.nc * sizeof(*packed));
    memcpy(packed + g.nm + g.nc, d->cand + CAP_MEMO + CAP_CTX, g.nn * sizeof(*packed));
    n = g.nm + g.nc + g.nn;
    int cnt = mf_send_order(packed, n, &d->policy, reason, d->charging, due, order);

    *allowed = backlog_allowed(&d->policy, reason, d->charging, due);
    int k = 0;

    *total = (uint32_t)cnt;
    for (uint32_t i = start; i < (uint32_t)cnt && k < max; i++) {
        out[k++] = packed[order[i]];
    }
    return k;
}

static void counted_as_pull(mf_dev_t *d, bool allowed, uint64_t now_ms)
{
    if (allowed) {
        d->last_pull_ms = now_ms;
        d->pulled_once = true;
    }
}

int mf_dev_pull(mf_dev_t *d, mf_pull_t reason, uint64_t now_ms, mf_seg_t *out, int max)
{
    bool allowed, due;
    uint32_t total;
    int n = ordered(d, reason, now_ms, 0, out, max, &total, &allowed, -1, &due);

    counted_as_pull(d, allowed, now_ms);
    return n;
}

int mf_dev_offer(mf_dev_t *d, mf_pull_t reason, uint16_t tag, uint32_t start, uint64_t now_ms, mf_seg_t *page, uint32_t *total)
{
    bool allowed, due;
    int due_in = -1;

    /* The first page is the pull: it decides whether a burst was due and then starts the burst timer. Later pages of the same ask (same tag)
     * must see the list the first one saw, so they reuse that decision instead of asking the timer it just moved. */
    if (start > 0 && d->offer_due_tag == (int32_t)tag) {
        due_in = d->offer_due;
    }
    int n = ordered(d, reason, now_ms, start, page, MF_OFFER_PAGE, total, &allowed, due_in, &due);

    if (start == 0) {
        d->offer_due = due;
        d->offer_due_tag = tag;
        counted_as_pull(d, allowed, now_ms);
    }
    return n;
}

/* ---------------------------------------------------------------- commands */

typedef struct {
    const uint32_t *recs;
    int nrecs;
    bool waiting;
    uint64_t oldest_ms;
} wait_t;

static int wait_cb(const mf_seg_t *g, void *ctx)
{
    wait_t *w = ctx;

    if (g->klass != MF_CLASS_INSTRUCTION || !eligible(g)) {
        return 0;
    }
    for (int i = 0; i < w->nrecs; i++) {
        if (w->recs[i] == g->rec) {
            return 0;
        }
    }
    if (!w->waiting || g->released.mono_ms < w->oldest_ms) {
        w->oldest_ms = g->released.mono_ms;
    }
    w->waiting = true;
    return 0;
}

static int set_states(mf_dev_t *d, const mf_cmd_t *c, mf_seg_state_t st)
{
    for (int i = 0; i < c->nrefs; i++) {
        for (int k = 0; k < c->refs[i].nseq; k++) {
            int r = mf_store_set_state(d->store, c->refs[i].rec, c->refs[i].seqs[k], st);

            /* a repeated command, or a segment that is already gone, is fine: the relay retries until it sees the state */
            if (r < 0 && r != -ENOENT && r != -EINVAL) {
                return r;
            }
        }
    }
    return 0;
}

int mf_dev_apply(mf_dev_t *d, const mf_cmd_t *c, uint64_t now_ms)
{
    int r;

    switch (c->kind) {
    case MF_CMD_MARK_SENT:
        return set_states(d, c, MF_SEG_SENT);
    case MF_CMD_CONFIRM:
        r = set_states(d, c, MF_SEG_CONFIRMED);
        if (r == 0 && d->charging) {
            mf_store_reclaim(d->store);
        }
        return r;
    case MF_CMD_ACK_PRIORITY: {
        wait_t w = {.recs = c->recs, .nrecs = c->nrecs};

        mf_store_scan(d->store, wait_cb, &w);
        d->memo_pending = w.waiting;        /* it ends when no memo waits, else restarts from the oldest that does */
        if (w.waiting) {
            d->press_ms = w.oldest_ms;
        }
        return 0;
    }
    case MF_CMD_SET_POLICY:
        persist(d, &c->policy);
        if (d->recording) {
            d->next_policy = c->policy;     /* the recording in progress keeps its rules */
            d->has_next = true;
        } else {
            adopt(d, &c->policy);
        }
        return 0;
    case MF_CMD_SET_ORDER:
        d->nrelays = c->nrelays;
        memcpy(d->relays, c->relays, sizeof(d->relays));
        d->order_version = c->order_version;
        return 0;
    case MF_CMD_HANDOVER:
        strcpy(d->held_by, c->relays[0]);
        return 0;
    case MF_CMD_RELEASE:
        mf_dev_disconnect(d, now_ms);
        return 0;
    case MF_CMD_SET_TIME:
        d->clock_offset_ms = (int64_t)c->wall_ms - (int64_t)now_ms;
        d->corrected = true;
        return 0;
    case MF_CMD_FORMAT_CARD:
        if (d->store->state != MF_STORE_BLANK && d->store->state != MF_STORE_FOREIGN) {
            return -EPERM;                  /* a working card is never formatted by a command */
        }
        return mf_store_format(d->store);
    case MF_CMD_POWER_OFF:
        return 0;                           /* the application acknowledges, then powers off (it owns the board and the button) */
    case MF_CMD_CAPTURE:
        return 0;                           /* the recorder obeys it and writes the answer: mf_rec_capture (core/mf_rec.h) */
    case MF_CMD_UNPAIR:
    case MF_CMD_FORGET_PHONE:
    case MF_CMD_SET_VIEWER:
        return 0;                           /* the application owns the keys and the bonds: app/src/mf_app.c does them and acknowledges */
    case MF_CMD_UPDATE_MODE:
        return 0;                           /* the application owns the board and the checks (core/mf_update.h): it answers with its own note */
    case MF_CMD_CUE:
        return 0;                           /* the application plays it (the board's indicators); the answer is the ack of mf_dev_reply_json */
    case MF_CMD_LISTEN:
        return 0;                           /* the recorder obeys it and writes the answer: mf_rec_listen (core/mf_rec.h) */
    case MF_CMD_OFFER:
        /* the page is made now (the first page counts as a pull at this moment) and written by mf_dev_reply_json */
        d->offer.n = mf_dev_offer(d, (mf_pull_t)c->offer.reason, c->offer.tag, c->offer.start, now_ms, d->offer.page, &d->offer.total);
        d->offer.start = c->offer.start;
        d->offer.tag = c->offer.tag;
        return 0;
    case MF_CMD_READ_SEGMENT:
        mf_xfer_start(&d->xfer, d->store, c->read.rec, c->read.seq, c->read.offset, c->read.length, c->read.chunk, c->read.tag);
        return 0;                           /* a refused range is an answer (segment_read), not a failure */
    default:
        return -ENOSYS;
    }
}

int mf_dev_reply_json(const mf_dev_t *d, const mf_cmd_t *c, int rc, char *buf, int cap)
{
    int len = 0;

    if (rc != 0) {
        return 0;
    }
    if (c->kind == MF_CMD_READ_SEGMENT) {
        const mf_xfer_t *x = &d->xfer;

        len = mf_note_segment_read_json(x->rec, x->seq, x->tag, x->size, x->offset, x->length, x->status, buf, cap);
    } else if (c->kind == MF_CMD_OFFER) {
        len = mf_note_offer_json(d->offer.tag, d->offer.start, d->offer.total, d->offer.page, d->offer.n, buf, cap);
    } else if (c->kind == MF_CMD_MARK_SENT || c->kind == MF_CMD_CONFIRM) {
        len = mf_note_ack_json(c->kind, c->refs, c->nrefs, buf, cap);
    } else if (c->kind == MF_CMD_POWER_OFF) {
        len = mf_note_power_off_ack_json(buf, cap);
    } else if (c->kind == MF_CMD_UNPAIR || c->kind == MF_CMD_FORGET_PHONE || c->kind == MF_CMD_SET_VIEWER) {
        len = mf_note_cmd_ack_json(c->kind, buf, cap);
    } else if (c->kind == MF_CMD_CUE) {
        len = mf_note_cue_json(c->cue, buf, cap);
    }
    return len > 0 ? len : 0;
}

int mf_dev_next_frame(mf_dev_t *d, uint8_t *buf, size_t cap)
{
    return mf_xfer_next(&d->xfer, buf, cap);
}

int mf_dev_take_note_json(mf_dev_t *d, char *buf, int cap)
{
    mf_note_t n;

    if (d->capture_note.pending) {          /* a capture the device ended by itself: the relay is told at once, a stale one is not kept for a later connection */
        d->capture_note.pending = false;
        return mf_note_capture_json(&d->capture_note.note, buf, cap);
    }
    if (d->listen_note.pending) {           /* a listen that ended without a turn (nobody spoke, or the owner pressed the button) */
        d->listen_note.pending = false;
        return mf_note_listen_json(&d->listen_note.note, buf, cap);
    }
    if (d->has_ready) {
        uint32_t seq = d->pending_ready_seq;

        d->has_ready = false;
        return mf_note_priority_ready_json(d->pending_ready_rec, &seq, 1, buf, cap);
    }
    while (mf_store_take_note(d->store, &n)) {
        int len = mf_note_json(&n, d->clock_offset_ms, buf, cap);

        if (len > 0) {
            return len;
        }
    }
    return 0;
}
