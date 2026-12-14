#include "mf_rec.h"

#include <errno.h>
#include <string.h>

#define SPEECH_FRAMES 10u              /* 200 ms of voiced frames inside a capture: someone spoke */
#define MAX_CONTEXT 64

static void pulse(mf_rec_t *r, mf_pulse_t kind)
{
    if (r->cfg.ind && r->cfg.ind->pulse) {
        r->cfg.ind->pulse(r->cfg.ind->ctx, kind);
    }
}

void mf_rec_cue(mf_rec_t *r, mf_cue_t kind)
{
    static const int8_t NEAREST[MF_CUE_COUNT] = {
        [MF_CUE_MEMO_START] = MF_PULSE_SHORT, [MF_CUE_ASK_START] = MF_PULSE_DOUBLE, [MF_CUE_END_OF_TURN] = MF_PULSE_DOUBLE, [MF_CUE_NOTHING_HEARD] = MF_PULSE_LONG,
        [MF_CUE_PROCESSING] = -1, [MF_CUE_DONE] = MF_PULSE_SHORT, [MF_CUE_ERROR] = MF_PULSE_LONG, [MF_CUE_NOT_SENT] = MF_PULSE_LONG, [MF_CUE_CONVERSATION_OVER] = MF_PULSE_DOUBLE,
    };

    if (!r->cfg.ind || kind <= MF_CUE_NONE || kind >= MF_CUE_COUNT) {
        return;
    }
    if (r->cfg.ind->cue) {
        r->cfg.ind->cue(r->cfg.ind->ctx, (uint8_t)kind);
    } else if (NEAREST[kind] >= 0) {
        pulse(r, (mf_pulse_t)NEAREST[kind]);
    }
}

/* The monotonic time of frame `f` when the current frame is `cur` at `now_ms`. */
static mf_stamp_t stamp_of(const mf_rec_t *r, uint64_t now_ms, uint32_t f)
{
    uint64_t mono = now_ms - (uint64_t)(r->frame - f) * MF_VAD_FRAME_MS;

    return (mf_stamp_t){.clock_ms = (uint64_t)((int64_t)mono + r->cfg.dev->clock_offset_ms), .mono_ms = mono};
}

static int max_rec_cb(const mf_seg_t *g, void *ctx)
{
    uint32_t *m = ctx;

    if (g->rec > *m) {
        *m = g->rec;
    }
    return 0;
}

void mf_rec_init(mf_rec_t *r, const mf_rec_cfg_t *cfg)
{
    uint32_t top = 0;

    memset(r, 0, sizeof(*r));
    r->cfg = *cfg;
    if (!r->cfg.segment_s) {
        r->cfg.segment_s = 600;
    }
    if (!r->cfg.tap_window_ms) {
        r->cfg.tap_window_ms = 400;
    }
    mf_vad_init(&r->vad);
    mf_preroll_init(&r->pre, cfg->preroll_buf, cfg->preroll_cap);
    mf_store_scan(cfg->dev->store, max_rec_cb, &top);     /* numbers keep going up across a restart */
    r->next_rec = top + 1;
}

static bool dev_recording(const mf_rec_t *r)
{
    return r->amb_open || r->cap_active || r->meet_active;
}

/* ---------------------------------------------------------------- ambient */

static int amb_close_info(const mf_rec_t *r, mf_close_t *info, uint64_t now_ms)
{
    uint32_t pf = 0, rf = 0;
    bool have = false;

    (void)now_ms;
    memset(info, 0, sizeof(*info));
    info->packets = r->amb_packets;
    if (r->cap_active) {
        pf = r->cap_press_frame;
        rf = r->frame;
        have = true;
    } else if (r->span_pending) {
        pf = r->span_pf;
        rf = r->span_rf;
        have = true;
    }
    if (have && pf <= r->amb_last_frame && rf >= r->amb_first_frame) {
        uint32_t s = (pf > r->amb_first_frame ? pf : r->amb_first_frame) - r->amb_first_frame;
        uint32_t e = (rf < r->amb_last_frame + 1 ? rf : r->amb_last_frame + 1) - r->amb_first_frame;

        info->has_span = true;
        info->span_start_ms = s * MF_VAD_FRAME_MS;
        info->span_end_ms = e * MF_VAD_FRAME_MS;
    }
    if (r->cfg.dev->corrected) {
        info->has_anchor = true;
        info->wall_start_ms = r->amb_start.clock_ms;
    }
    return 0;
}

static void amb_close(mf_rec_t *r, uint64_t now_ms, uint32_t *ev)
{
    mf_close_t info;

    if (!r->amb_open) {
        return;
    }
    amb_close_info(r, &info, now_ms);
    mf_store_close(r->cfg.dev->store, MF_LANE_AMBIENT, &info, NULL);
    r->amb_open = false;
    if (r->span_pending && r->span_rf <= r->amb_last_frame) {
        r->span_pending = false;              /* the span is on a segment now */
    }
    mf_preroll_clear(&r->pre);                /* what it held is in the segment */
    if (!dev_recording(r)) {
        r->cfg.dev->recording = false;
    }
    *ev |= MF_EV_AMBIENT_STOPPED;
}

/* Open a segment whose first packet is frame `first`. */
static int amb_open(mf_rec_t *r, uint64_t now_ms, uint32_t first, uint32_t *ev)
{
    mf_seg_t g;

    if (!r->amb_rec_ready) {
        r->amb_rec = r->next_rec++;
        r->amb_seq = 0;
        r->amb_rec_ready = true;
    }
    memset(&g, 0, sizeof(g));
    g.rec = r->amb_rec;
    g.seq = r->amb_seq;
    g.klass = r->meet_active ? MF_CLASS_MEETING : MF_CLASS_NORMAL;
    g.start = stamp_of(r, now_ms, first);
    r->amb_err = mf_store_begin(r->cfg.dev->store, MF_LANE_AMBIENT, &g);
    if (r->amb_err < 0) {
        return -1;                            /* storage full or gone: the memo lane may still work */
    }
    r->amb_seq++;
    r->amb_open = true;
    r->amb_first_frame = first;
    r->amb_last_frame = first;
    r->amb_packets = 0;
    r->amb_start = g.start;
    mf_dev_recording_started(r->cfg.dev);
    *ev |= MF_EV_AMBIENT_STARTED;
    return 0;
}

static void amb_put(mf_rec_t *r, uint32_t frame, const uint8_t *pkt, uint16_t len, uint64_t now_ms, uint32_t *ev)
{
    int e = mf_store_append(r->cfg.dev->store, MF_LANE_AMBIENT, pkt, len);

    if (e < 0) {
        r->amb_err = e;
        amb_close(r, now_ms, ev);             /* full or gone: stop; recording resumes at the next onset if space came back (a commanded capture ends) */
        return;
    }
    r->amb_packets++;
    r->amb_last_frame = frame;
}

/* ---------------------------------------------------------------- memo */

typedef struct {
    uint64_t press_ms, window_ms;
    uint32_t n;
    struct {
        uint32_t rec, seq;
    } hit[MAX_CONTEXT];
} ctx_scan_t;

static int ctx_cb(const mf_seg_t *g, void *c)
{
    ctx_scan_t *s = c;
    uint64_t end = g->start.mono_ms + g->length_ms;

    if (g->lane != MF_LANE_AMBIENT || g->klass != MF_CLASS_NORMAL || (g->flags & (MF_SEGF_OPEN | MF_SEGF_DROPPED)) || g->state == MF_SEG_CONFIRMED) {
        return 0;
    }
    if (g->start.mono_ms < s->press_ms && end + s->window_ms >= s->press_ms && s->n < MAX_CONTEXT) {
        s->hit[s->n].rec = g->rec;
        s->hit[s->n].seq = g->seq;
        s->n++;
    }
    return 0;
}

static void mark_context(mf_rec_t *r, uint32_t memo_rec)
{
    ctx_scan_t s = {.press_ms = r->cap_press.mono_ms, .window_ms = (uint64_t)r->cfg.dev->policy.ptt.context_window_s * 1000u};

    mf_store_scan(r->cfg.dev->store, ctx_cb, &s);
    for (uint32_t i = 0; i < s.n; i++) {
        mf_store_set_class(r->cfg.dev->store, s.hit[i].rec, s.hit[i].seq, MF_CLASS_CONTEXT, memo_rec);
    }
}

/* Forget the pattern and the action of the capture that just ended. */
static void cap_clear(mf_rec_t *r)
{
    r->cap_active = false;
    r->pat_open = false;
    r->pat_n = 0;
    r->cap_resolved = false;
    r->cap_kind = 0;
    r->cap_action[0] = '\0';
    r->cap_cue = MF_CUE_NONE;
    r->cap_silence_ms = 0;
    r->cap_quiet = 0;
    r->cap_nmarks = 0;
    r->cap_listen = false;
    r->cap_thread[0] = '\0';
    r->cap_turn = 0;
    r->cfg.dev->capturing = false;
}

/* Open the capture at the first press edge (or at a listen command): a memo lane segment from now, so the pattern's wait costs no speech. No cue here: the pattern is not known yet. */
static bool cap_open(mf_rec_t *r, uint64_t now_ms, bool want_ambient, uint32_t *ev)
{
    mf_seg_t g;

    /* seal the ambient segment at the press, so the last words before it are in a finished, hashable segment */
    if (r->amb_open) {
        amb_close(r, now_ms, ev);
        if (want_ambient) {
            amb_open(r, now_ms, r->frame, ev);
        }
    }
    memset(&g, 0, sizeof(g));
    g.rec = r->next_rec;
    g.seq = 0;
    g.klass = MF_CLASS_INSTRUCTION;
    g.start = stamp_of(r, now_ms, r->frame);
    if (mf_store_begin(r->cfg.dev->store, MF_LANE_MEMO, &g) < 0) {
        mf_rec_cue(r, MF_CUE_NOTHING_HEARD);   /* no room for even a memo: the owner is told at once */
        *ev |= MF_EV_MEMO_DISCARDED;
        return false;
    }
    r->next_rec++;
    cap_clear(r);
    r->cap_active = true;
    r->cap_rec = g.rec;
    r->cap_press_frame = r->frame;
    r->cap_press_ms = now_ms;
    r->cap_press = g.start;
    r->cap_voiced = 0;
    r->cap_speech = false;
    mf_dev_recording_started(r->cfg.dev);
    *ev |= MF_EV_MEMO_STARTED;
    return true;
}

/* The hold gesture (and a board with no buttons map in its policy) keeps the old start: one short pulse at the press. */
static void cap_start(mf_rec_t *r, uint64_t now_ms, bool want_ambient, uint32_t *ev)
{
    if (cap_open(r, now_ms, want_ambient, ev)) {
        mf_rec_cue(r, MF_CUE_MEMO_START);
    }
}

static void cap_discard(mf_rec_t *r, bool cue, uint64_t now_ms, uint32_t *ev)
{
    mf_store_discard(r->cfg.dev->store, MF_LANE_MEMO);
    cap_clear(r);
    if (cue) {
        mf_rec_cue(r, MF_CUE_NOTHING_HEARD);
    }
    *ev |= MF_EV_MEMO_DISCARDED;
    if (!dev_recording(r)) {
        r->cfg.dev->recording = false;
    }
    (void)now_ms;
}

static void cap_finish(mf_rec_t *r, uint64_t now_ms, uint32_t *ev)
{
    mf_close_t info;
    mf_seg_t memo;
    bool ask = r->cap_cue == MF_CUE_ASK_START, listen = r->cap_listen;

    if (!r->cap_speech) {
        cap_discard(r, !listen, now_ms, ev);  /* a pocket tap: nothing was said */
        return;
    }
    memset(&info, 0, sizeof(info));
    info.has_memo = true;
    info.pressed = r->cap_press;
    info.released = stamp_of(r, now_ms, r->frame);
    if (r->cfg.dev->corrected) {
        info.has_anchor = true;
        info.wall_start_ms = r->cap_press.clock_ms;
    }
    info.voice.press = r->cap_kind;
    info.voice.turn = r->cap_turn;
    info.voice.nmarks = r->cap_nmarks;
    memcpy(info.voice.action, r->cap_action, sizeof(info.voice.action));
    memcpy(info.voice.thread_id, r->cap_thread, sizeof(info.voice.thread_id));
    memcpy(info.voice.marks, r->cap_marks, sizeof(info.voice.marks));
    if (mf_store_close(r->cfg.dev->store, MF_LANE_MEMO, &info, &memo) < 0) {
        cap_clear(r);
        mf_rec_cue(r, MF_CUE_NOTHING_HEARD);
        *ev |= MF_EV_MEMO_DISCARDED;
        return;
    }
    cap_clear(r);
    r->span_pending = true;
    r->span_pf = r->cap_press_frame;
    r->span_rf = r->frame;
    mark_context(r, memo.rec);
    mf_dev_memo_closed(r->cfg.dev, &memo, now_ms);
    /* An Ask that no relay is there to hear is kept on the card and goes later, but it will not be answered now: the owner is told */
    mf_rec_cue(r, ask && !r->cfg.dev->held_by[0] ? MF_CUE_NOT_SENT : MF_CUE_END_OF_TURN);
    *ev |= MF_EV_MEMO_KEPT;
    if (!dev_recording(r)) {
        r->cfg.dev->recording = false;
    }
}

/* ---------------------------------------------------------------- the press pattern */

/* Is any pattern with more presses than `n` (or a hold, when n is 1) switched on? Then the count must wait for the tap window. */
static bool more_after(const mf_buttons_t *b, unsigned n)
{
    if (n == 1) {
        return !mf_button_is_off(&b->press[MF_PRESS_DOUBLE - 1]) || !mf_button_is_off(&b->press[MF_PRESS_TRIPLE - 1]) || !mf_button_is_off(&b->press[MF_PRESS_HOLD - 1]);
    }
    return n == 2 && !mf_button_is_off(&b->press[MF_PRESS_TRIPLE - 1]);
}

static void mark_cue(mf_rec_t *r, mf_cue_t k, uint64_t now_ms)
{
    if (r->cap_nmarks < MF_CUE_MARKS && k != MF_CUE_NONE) {
        r->cap_marks[r->cap_nmarks].at_ms = (uint32_t)(now_ms - r->cap_press_ms);
        r->cap_marks[r->cap_nmarks].len_ms = mf_cue_total_ms(k, true, true);
        r->cap_nmarks++;
    }
}

/* The pattern is known. An action that is off drops the capture; any other plays its start cue, and the capture goes on under the action's rules. */
static void pat_resolve(mf_rec_t *r, mf_press_t press, uint64_t now_ms, uint32_t *ev)
{
    const mf_button_t *b = &mf_buttons_of(&r->cfg.dev->policy)->press[press - 1];

    r->pat_open = false;
    if (mf_button_is_off(b)) {
        cap_discard(r, true, now_ms, ev);
        return;
    }
    r->cap_resolved = true;
    r->cap_kind = (uint8_t)press;
    strncpy(r->cap_action, b->action, sizeof(r->cap_action) - 1);
    r->cap_cue = b->cue;
    r->cap_silence_ms = b->silence_end_ms;
    r->cfg.dev->capturing = true;
    *ev |= MF_EV_ACTION_STARTED;
    mf_rec_cue(r, (mf_cue_t)b->cue);
    mark_cue(r, (mf_cue_t)b->cue, now_ms);
    if (press == MF_PRESS_DOUBLE) {
        *ev |= MF_EV_DOUBLE_TAP;
    }
}
/* ---------------------------------------------------------------- the commanded capture */

static uint32_t meet_elapsed_s(const mf_rec_t *r, uint64_t now_ms)
{
    return (uint32_t)((now_ms - r->meet_start_ms) / 1000u);
}

/* The reason a segment could not be opened or written, from the store's error. */
static uint8_t store_reason(int err)
{
    return err == -ENOSPC ? MF_CAPTURE_R_STORAGE_FULL : (err == -ENODEV ? MF_CAPTURE_R_NO_STORAGE : MF_CAPTURE_R_STORAGE_ERROR);
}

/* End the capture: close its segment (the audio is in a hashed, anchored segment and nothing is lost), put the ambient recording's numbers back, and say so.
 * `out` is the answer to a stop command; without it the relay is told by a note of the device's own, when one holds the device. */
static void meet_end(mf_rec_t *r, uint8_t reason, bool by_command, uint64_t now_ms, uint32_t *ev, mf_capture_note_t *out)
{
    mf_dev_t *dev = r->cfg.dev;
    mf_capture_note_t n = {.state = MF_CAPTURE_STOPPED, .reason = reason, .by_command = by_command, .rec = r->meet_rec, .elapsed_s = meet_elapsed_s(r, now_ms)};

    r->meet_active = false;
    dev->capture.active = false;
    amb_close(r, now_ms, ev);
    r->amb_rec = r->saved_rec;
    r->amb_seq = r->saved_seq;
    r->amb_rec_ready = r->saved_ready;
    if (!dev_recording(r)) {
        dev->recording = false;
    }
    if (reason == MF_CAPTURE_R_BUTTON) {
        pulse(r, MF_PULSE_DOUBLE);
    } else if (reason == MF_CAPTURE_R_LOW_BATTERY || reason == MF_CAPTURE_R_STORAGE_FULL || reason == MF_CAPTURE_R_STORAGE_ERROR) {
        pulse(r, MF_PULSE_LONG);              /* the owner is told at once that the meeting is not being recorded any more */
    }
    mf_dev_reset_event(dev, now_ms);
    if (out) {
        *out = n;
        return;
    }
    *ev |= MF_EV_CAPTURE_STOPPED;
    if (dev->held_by[0]) {
        dev->capture_note.note = n;
        dev->capture_note.pending = true;
    }
}

typedef struct {
    uint32_t rec;
    bool found;
} in_use_t;

static int rec_in_use_cb(const mf_seg_t *g, void *ctx)
{
    in_use_t *u = ctx;

    u->found = u->found || g->rec == u->rec;
    return u->found;
}

static bool rec_in_use(const mf_rec_t *r, uint32_t rec)
{
    in_use_t u = {.rec = rec};

    if ((r->amb_rec_ready && r->amb_rec == rec) || (r->cap_rec == rec && r->cap_rec != 0)) {
        return true;
    }
    (void)mf_store_scan(r->cfg.dev->store, rec_in_use_cb, &u);
    return u.found;
}

int mf_rec_capture(mf_rec_t *r, const mf_cmd_t *c, uint64_t now_ms, char *buf, int cap)
{
    mf_dev_t *dev = r->cfg.dev;
    mf_capture_note_t n = {.by_command = true};
    uint32_t ev = 0;

    if (!c->capture.on) {
        if (r->meet_active) {
            meet_end(r, MF_CAPTURE_R_OWNER, true, now_ms, &ev, &n);
        } else {
            n.state = MF_CAPTURE_STOPPED;              /* nothing was running: the answer is the same */
            n.reason = MF_CAPTURE_R_OWNER;
        }
        return mf_note_capture_json(&n, buf, cap);
    }
    n.rec = c->capture.rec;
    n.max_s = c->capture.max_s;
    n.state = MF_CAPTURE_REFUSED;
    if (r->meet_active) {
        if (r->meet_rec == c->capture.rec) {
            n.state = MF_CAPTURE_STARTED;              /* the same command again (a relay that did not see the answer): nothing changes */
            n.max_s = r->meet_max_s;
            n.elapsed_s = meet_elapsed_s(r, now_ms);
        } else {
            n.reason = MF_CAPTURE_R_BUSY;
        }
    } else if (!dev->charging && dev->battery_pct <= MF_CAPTURE_MIN_BATT_PCT) {
        n.reason = MF_CAPTURE_R_LOW_BATTERY;
    } else if (rec_in_use(r, c->capture.rec)) {
        n.reason = MF_CAPTURE_R_RECORDING_ID_IN_USE;   /* the server's number must not join a recording the device already holds */
    } else {
        /* a normal segment in progress ends here: the speech goes on in the meeting segment */
        amb_close(r, now_ms, &ev);
        r->saved_rec = r->amb_rec;
        r->saved_seq = r->amb_seq;
        r->saved_ready = r->amb_rec_ready;
        r->amb_rec = c->capture.rec;
        r->amb_seq = 0;
        r->amb_rec_ready = true;
        r->meet_active = true;
        if (amb_open(r, now_ms, r->frame, &ev) < 0) {
            r->meet_active = false;
            r->amb_rec = r->saved_rec;
            r->amb_seq = r->saved_seq;
            r->amb_rec_ready = r->saved_ready;
            n.reason = store_reason(r->amb_err);
        } else {
            if (c->capture.rec >= r->next_rec) {
                r->next_rec = c->capture.rec + 1;      /* the device's own numbers stay above the server's */
            }
            r->meet_rec = c->capture.rec;
            r->meet_max_s = c->capture.max_s;
            r->meet_start_ms = now_ms;
            dev->capture.active = true;
            dev->capture.rec = r->meet_rec;
            dev->capture.max_s = r->meet_max_s;
            dev->capture.start_ms = now_ms;
            mf_dev_reset_event(dev, now_ms);
            n.state = MF_CAPTURE_STARTED;
        }
    }
    return mf_note_capture_json(&n, buf, cap);
}

/* ---------------------------------------------------------------- listen */

/* A listen that ends with no turn: the capture is dropped with no cue, and the relay gets a note. */
static void listen_ended(mf_rec_t *r, mf_listen_state_t state, mf_listen_reason_t reason, uint64_t now_ms, uint32_t *ev)
{
    mf_dev_t *dev = r->cfg.dev;
    mf_listen_note_t n = {.state = (uint8_t)state, .reason = (uint8_t)reason};

    memcpy(n.thread_id, r->cap_thread, sizeof(n.thread_id));
    cap_discard(r, false, now_ms, ev);
    dev->listen_note.note = n;
    dev->listen_note.pending = true;
    *ev |= MF_EV_LISTEN_ENDED;
}

int mf_rec_listen(mf_rec_t *r, const mf_cmd_t *c, uint64_t now_ms, char *buf, int cap)
{
    mf_dev_t *dev = r->cfg.dev;
    mf_listen_note_t n = {.state = MF_LISTEN_REFUSED};
    uint32_t ev = 0;

    memcpy(n.thread_id, c->listen.thread_id, sizeof(n.thread_id));
    if (r->cap_active || r->meet_active) {
        n.reason = MF_LISTEN_R_BUSY;                   /* a press, a memo or a meeting has the microphone */
    } else if (!dev->charging && dev->battery_pct <= MF_CAPTURE_MIN_BATT_PCT) {
        n.reason = MF_LISTEN_R_LOW_BATTERY;
    } else if (!cap_open(r, now_ms, r->amb_open, &ev)) {
        n.reason = MF_LISTEN_R_STORAGE_ERROR;
    } else {
        const mf_buttons_t *bm = mf_buttons_of(&dev->policy);
        uint16_t wait = 1500;

        for (int i = 0; i < MF_PRESSES; i++) {
            if (strcmp(bm->press[i].action, c->listen.action) == 0 && bm->press[i].silence_end_ms) {
                wait = bm->press[i].silence_end_ms;   /* the turn ends as the action's own button would end it */
                break;
            }
        }
        r->cap_listen = true;
        r->cap_resolved = true;
        r->cap_kind = 0;
        strncpy(r->cap_action, c->listen.action, sizeof(r->cap_action) - 1);
        memcpy(r->cap_thread, c->listen.thread_id, sizeof(r->cap_thread));
        r->cap_turn = c->listen.turn;
        r->cap_cue = MF_CUE_NONE;
        r->cap_silence_ms = wait;
        r->listen_until_ms = now_ms + (uint64_t)c->listen.wait_s * 1000u;
        dev->capturing = true;
        mf_dev_reset_event(dev, now_ms);
        n.state = MF_LISTEN_STARTED;
    }
    return mf_note_listen_json(&n, buf, cap);
}

/* ---------------------------------------------------------------- the frame */

uint32_t mf_rec_frame(mf_rec_t *r, const int16_t pcm[MF_FRAME_SAMPLES], bool button_down, uint64_t now_ms)
{
    mf_dev_t *dev = r->cfg.dev;
    const mf_policy_t *pol = &dev->policy;
    uint8_t pkt[MF_MAX_PACKET];
    uint32_t ev = 0;
    mf_vad_out_t vo;
    bool down_edge = button_down && !r->prev_down, up_edge = !button_down && r->prev_down;
    int len = r->cfg.encode(r->cfg.encode_ctx, pcm, pkt, sizeof(pkt));
    bool ptt_mode = pol->detector.mode == MF_DETECT_PUSH_TO_TALK;

    r->prev_down = button_down;
    mf_vad_frame(&r->vad, pcm, pol->detector.threshold_db, pol->detector.hangover_s, &vo);
    mf_preroll_set_seconds(&r->pre, pol->detector.preroll_s);
    if (vo.voiced || down_edge) {
        (void)mf_store_wake(dev->store);      /* a sleeping card starts now, ahead of the onset that will need it */
    }
    if (down_edge) {
        mf_dev_reset_event(dev, now_ms);      /* a button press */
        r->down_since_ms = now_ms;
        r->long_fired = false;
    }
    if (vo.onset) {
        mf_dev_reset_event(dev, now_ms);      /* speech starts */
    }

    /* the commanded capture ends here, before this frame's audio is placed: at its longest length, on a low cell, or on a long press (a memo that the
     * press began is not a memo: it is dropped, and the capture is what the press meant to end) */
    if (r->meet_active) {
        if (now_ms - r->meet_start_ms >= (uint64_t)r->meet_max_s * 1000u) {
            meet_end(r, MF_CAPTURE_R_MAX_LENGTH, false, now_ms, &ev, NULL);
        } else if (!dev->charging && dev->battery_pct <= MF_CAPTURE_MIN_BATT_PCT) {
            meet_end(r, MF_CAPTURE_R_LOW_BATTERY, false, now_ms, &ev, NULL);
        } else if (button_down && !r->long_fired && !ptt_mode && pol->ptt.gesture == MF_MEMO_GESTURE_TAP && now_ms - r->down_since_ms >= MF_LONG_PRESS_MS) {
            r->long_fired = true;
            if (r->cap_active) {
                cap_discard(r, false, now_ms, &ev);
            }
            meet_end(r, MF_CAPTURE_R_BUTTON, false, now_ms, &ev, NULL);
        }
    }

    bool want_ambient = (r->meet_active || pol->detector.mode == MF_DETECT_ALWAYS_RECORD) ? true : ptt_mode ? button_down : vo.active;

    /* the memo gesture */
    if (!ptt_mode) {
        if (pol->ptt.gesture == MF_MEMO_GESTURE_TAP) {
            /* The press patterns: the first press opens the capture (no speech is lost to the wait) and the pattern is counted from there. */
            const mf_buttons_t *bm = mf_buttons_of(pol);

            if (down_edge) {
                if (r->cap_active && r->cap_resolved) {
                    if (r->cap_listen && !r->cap_speech) {
                        listen_ended(r, MF_LISTEN_STOPPED, MF_LISTEN_R_BUTTON, now_ms, &ev);   /* the owner pressed before they spoke */
                    } else {
                        cap_finish(r, now_ms, &ev);       /* a press after the pattern ends the capture */
                    }
                } else if (r->cap_active && r->pat_open) {
                    r->pat_n++;
                    r->pat_down_ms = now_ms;
                    if (r->pat_n >= 3 || !more_after(bm, r->pat_n)) {
                        pat_resolve(r, (mf_press_t)(r->pat_n >= 3 ? MF_PRESS_TRIPLE : r->pat_n), now_ms, &ev);
                    }
                } else if (!r->cap_active) {
                    if (cap_open(r, now_ms, want_ambient, &ev)) {
                        r->pat_open = true;
                        r->pat_n = 1;
                        r->pat_down_ms = now_ms;
                        if (!more_after(bm, 1)) {
                            pat_resolve(r, MF_PRESS_SINGLE, now_ms, &ev);
                        }
                    }
                }
            }
            if (up_edge) {
                r->pat_up_ms = now_ms;
                if (r->cap_active && r->cap_resolved && r->cap_kind == MF_PRESS_HOLD) {
                    cap_finish(r, now_ms, &ev);           /* a hold is push to talk: it ends on release */
                }
            }
            if (r->cap_active && r->pat_open) {
                if (button_down && r->pat_n == 1 && now_ms - r->pat_down_ms >= MF_HOLD_MS && !mf_button_is_off(&bm->press[MF_PRESS_HOLD - 1])) {
                    pat_resolve(r, MF_PRESS_HOLD, now_ms, &ev);
                } else if (!button_down && now_ms - r->pat_up_ms > bm->tap_window_ms) {
                    pat_resolve(r, (mf_press_t)r->pat_n, now_ms, &ev);
                }
            }
        } else {
            if (down_edge && !r->cap_active) {
                cap_start(r, now_ms, want_ambient, &ev);
            }
            if (up_edge && r->cap_active) {
                cap_finish(r, now_ms, &ev);
            }
        }
    }

    if (r->cap_active && len > 0) {
        if (mf_store_append(dev->store, MF_LANE_MEMO, pkt, (uint16_t)len) < 0) {
            cap_finish(r, now_ms, &ev);                   /* the lane is full: keep what there is */
        } else {
            if (vo.voiced) {
                r->cap_quiet = 0;
                if (++r->cap_voiced >= SPEECH_FRAMES) {
                    r->cap_speech = true;
                }
            } else {
                r->cap_quiet++;
            }
            uint64_t el = now_ms - r->cap_press_ms;

            if (r->cap_listen && !r->cap_speech && now_ms >= r->listen_until_ms) {
                listen_ended(r, MF_LISTEN_TIMEOUT, MF_LISTEN_R_NONE, now_ms, &ev);   /* nobody spoke in time: dropped with no cue */
            } else if (!r->cap_listen && !r->cap_speech && el >= (uint64_t)pol->ptt.discard_without_speech_s * 1000u) {
                cap_discard(r, true, now_ms, &ev);        /* no speech in the first seconds: a tap in a pocket */
            } else if (r->cap_resolved && r->cap_silence_ms && r->cap_voiced >= MF_SILENCE_MIN_SPEECH_FRAMES &&
                       (uint64_t)r->cap_quiet * MF_VAD_FRAME_MS >= (uint64_t)r->cap_silence_ms + MF_SILENCE_CONFIRM_MS) {
                cap_finish(r, now_ms, &ev);               /* the owner stopped talking: the wait, then the confirm, and the turn is over */
            } else if (el >= (uint64_t)pol->ptt.max_s * 1000u) {
                cap_finish(r, now_ms, &ev);               /* never stopped: ends at the cap and is still sent */
            }
        }
    }

    /* ambient */
    if (len > 0) {
        if (want_ambient && !r->amb_open) {
            uint32_t first = r->frame;

            if (pol->detector.mode == MF_DETECT_ALWAYS_ON && !r->meet_active && mf_preroll_count(&r->pre)) {
                uint32_t oldest;
                uint8_t tmp[MF_MAX_PACKET];
                uint16_t n;

                /* the pre-roll first, then the live packets: the first words are never lost */
                first = r->frame - mf_preroll_count(&r->pre);
                if (amb_open(r, now_ms, first, &ev) == 0) {
                    while (mf_preroll_pop(&r->pre, &oldest, tmp, sizeof(tmp), &n)) {
                        amb_put(r, oldest, tmp, n, now_ms, &ev);
                    }
                }
            } else {
                amb_open(r, now_ms, first, &ev);
            }
        }
        if (r->amb_open) {
            amb_put(r, r->frame, pkt, (uint16_t)len, now_ms, &ev);
            if (r->amb_open && r->amb_packets * MF_VAD_FRAME_MS >= r->cfg.segment_s * 1000u) {
                amb_close(r, now_ms, &ev);                /* rotation: a new segment every 10 minutes, opened by the next frame */
            }
        } else if (!want_ambient && pol->detector.mode == MF_DETECT_ALWAYS_ON) {
            mf_preroll_push(&r->pre, r->frame, pkt, (uint16_t)len);
        }
    }
    if (r->amb_open && !want_ambient) {
        amb_close(r, now_ms, &ev);
    }
    if (r->meet_active && !r->amb_open && r->amb_err < 0) {
        meet_end(r, store_reason(r->amb_err), false, now_ms, &ev, NULL);     /* the card is full or failed: the store's own policy has said no */
    }
    if ((r->amb_open || r->cap_active) && now_ms - r->last_sync_ms >= 1000u) {
        mf_store_sync(dev->store);
        r->last_sync_ms = now_ms;
    }
    r->frame++;
    return ev;
}

uint32_t mf_rec_drop_capture(mf_rec_t *r, uint64_t now_ms)
{
    uint32_t ev = 0;

    if (r->cap_active) {
        cap_discard(r, false, now_ms, &ev);
    }
    return ev;
}

bool mf_rec_busy(const mf_rec_t *r)
{
    mf_detect_t mode = r->cfg.dev->policy.detector.mode;

    return r->amb_open || r->cap_active || r->meet_active || r->vad.active || r->span_pending || mode != MF_DETECT_ALWAYS_ON;
}

void mf_rec_mic_slept(mf_rec_t *r)
{
    mf_preroll_clear(&r->pre);                /* what it holds ends before the sleep: the words that follow do not continue it */
    mf_vad_resume(&r->vad);
}

void mf_rec_stop(mf_rec_t *r, uint64_t now_ms)
{
    uint32_t ev = 0;

    if (r->cap_active) {
        cap_finish(r, now_ms, &ev);
    }
    if (r->meet_active) {
        meet_end(r, MF_CAPTURE_R_POWER_OFF, false, now_ms, &ev, NULL);     /* the segment is closed, hashed and anchored; the note goes out if a relay still holds the device */
    }
    amb_close(r, now_ms, &ev);
}
