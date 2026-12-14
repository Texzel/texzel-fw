#include "mf_proto.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "mf_b64u.h"
#include "mf_json.h"
#include "mf_safe.h"
#include "mf_update.h"
#include "mf_xfer.h"

#define TOKENS 256

/* ---------------------------------------------------------------- names on the wire */

static const char *const UPLOAD[] = {"immediate", "bursts", "charging", "manual"};
static const char *const DETECT[] = {"always_on", "push_to_talk", "always_record"};
static const char *const STORAGE_KIND[] = {"sd_card", "sd_nand", "flash"};
static const char *const MIC[] = {"pdm", "t5838", "i2s"};
static const char *const RAM[] = {"small", "medium", "large"};
static const char *const PHASE[] = {"fast", "quick", "normal", "slow", "sleep", "priority", "held"};
static const char *const STORE_STATE[] = {"ok", "no_storage", "foreign_card", "blank_card", "io_error", "full"};
static const char *const SEG_STATE[] = {"new", "sent", "confirmed"};
static const char *const CLASS[] = {"instruction", "context", "normal", "meeting"};
static const char *const ON_FULL[] = {"stop", "overwrite_confirmed"};
static const char *const CMD_NAMES[] = {"confirm", "mark_sent", "ack_priority", "set_policy", "set_order", "handover", "release", "set_time", "format_card", "read_segment", "offer", "power_off", "capture", "unpair", "forget_phone", "set_viewer", "update_mode", "cue", "listen"};
static const char *const PRESS[] = {"single", "double", "triple", "hold"};            /* mf_press_t - 1 */
static const char *const LISTEN_STATE[] = {"started", "refused", "timeout", "stopped"};
static const char *const LISTEN_REASON[] = {"", "busy", "low_battery", "storage_full", "storage_error", "no_storage", "power_off", "button"};

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int index_of(const mf_jdoc_t *d, int t, const char *const *names, int n)
{
    for (int i = 0; i < n; i++) {
        if (mf_json_streq(d, t, names[i])) {
            return i;
        }
    }
    return -1;
}

bool mf_rec_parse(const char *id, uint32_t *rec)
{
    uint64_t v = 0;

    if (id[0] != 'r' || !id[1]) {
        return false;
    }
    for (const char *p = id + 1; *p; p++) {
        if (*p < '0' || *p > '9' || v > 0xFFFFFFFFull / 10) {
            return false;
        }
        v = v * 10 + (uint64_t)(*p - '0');
    }
    if (v > 0xFFFFFFFFull) {
        return false;
    }
    *rec = (uint32_t)v;
    return true;
}

/* ---------------------------------------------------------------- policy */

/* Press = Memo, Double = Ask, Triple and Hold off. Ask ends on 1.5 s of silence, a Memo only on a press. */
static const mf_buttons_t DEFAULT_BUTTONS = {
    .present = false,
    .tap_window_ms = MF_TAP_WINDOW_MS_DEFAULT,
    .press = {
        [MF_PRESS_SINGLE - 1] = {.action = "memo", .cue = MF_CUE_MEMO_START, .listen_after_reply = false, .silence_end_ms = 0},
        [MF_PRESS_DOUBLE - 1] = {.action = "ask", .cue = MF_CUE_ASK_START, .listen_after_reply = true, .silence_end_ms = 1500},
        [MF_PRESS_TRIPLE - 1] = {.action = "off"},
        [MF_PRESS_HOLD - 1] = {.action = "off"},
    },
};

void mf_buttons_default(mf_buttons_t *b)
{
    *b = DEFAULT_BUTTONS;
    b->present = true;
}

const mf_buttons_t *mf_buttons_of(const mf_policy_t *p)
{
    return p->buttons.present ? &p->buttons : &DEFAULT_BUTTONS;
}

bool mf_button_is_off(const mf_button_t *b)
{
    return b->action[0] == '\0' || strcmp(b->action, "off") == 0;
}

void mf_policy_default(mf_policy_t *p, uint32_t version)
{
    memset(p, 0, sizeof(*p));
    p->buttons = DEFAULT_BUTTONS;
    p->version = version;
    p->upload.mode = MF_UPLOAD_BURSTS;
    p->upload.burst_minutes = 30;
    p->adv.steps[0] = (mf_adv_step_t){30, 100};
    p->adv.steps[1] = (mf_adv_step_t){120, 500};
    p->adv.steps[2] = (mf_adv_step_t){600, 1000};
    p->adv.steps[3] = (mf_adv_step_t){1800, 2000};
    p->adv.nsteps = 4;
    p->adv.sleep_on_s = 5;
    p->adv.sleep_interval_ms = 1000;
    p->adv.sleep_off_s = 55;
    p->adv.fast_reset_s = 30;
    p->detector.mode = MF_DETECT_ALWAYS_ON;
    p->detector.threshold_db = 9;
    p->detector.hangover_s = 10;
    p->detector.preroll_s = 3;
    p->storage = (mf_store_policy_t){.warn_pct = 80, .full_pct = 95, .on_full = MF_ON_FULL_STOP};
    p->ptt.gesture = MF_MEMO_GESTURE_TAP;
    p->ptt.max_s = 60;
    p->ptt.context_window_s = 600;
    p->ptt.discard_without_speech_s = 5;
    p->ptt.priority[0] = (mf_adv_step_t){120, 100};
    p->ptt.priority[1] = (mf_adv_step_t){600, 250};
    p->ptt.priority[2] = (mf_adv_step_t){7200, 1000};
    p->ptt.npriority = 3;
}

static bool get_int(const mf_jdoc_t *d, int obj, const char *key, int64_t lo, int64_t hi, int64_t *out)
{
    int64_t v;

    if (!mf_json_int(d, mf_json_get(d, obj, key), &v) || v < lo || v > hi) {
        return false;
    }
    *out = v;
    return true;
}

static bool get_enum(const mf_jdoc_t *d, int obj, const char *key, const char *const *names, int n, uint8_t *out)
{
    int i = index_of(d, mf_json_get(d, obj, key), names, n);

    if (i < 0) {
        return false;
    }
    *out = (uint8_t)i;
    return true;
}

static bool get_steps(const mf_jdoc_t *d, int arr, mf_adv_step_t *steps, uint8_t *n)
{
    if (arr < 0 || d->tok[arr].type != MF_J_ARR || d->tok[arr].size < 1 || d->tok[arr].size > MF_MAX_STEPS) {
        return false;
    }
    int k = 0;

    for (int e = mf_json_first(d, arr); e >= 0 && e < d->tok[arr].next; e = d->tok[e].next) {
        int64_t until, interval;

        if (!get_int(d, e, "until_s", 1, 65535, &until) || !get_int(d, e, "interval_ms", 20, 10240, &interval)) {
            return false;
        }
        steps[k++] = (mf_adv_step_t){(uint16_t)until, (uint16_t)interval};
    }
    *n = (uint8_t)k;
    return true;
}

/* An id the server chose for an action or a thread: printable, no quotes or spaces, at most `cap` - 1 characters. */
static bool id_ok(const char *s)
{
    if (!s[0]) {
        return false;
    }
    for (; *s; s++) {
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '_' || *s == '-' || *s == '.' || *s == ':')) {
            return false;
        }
    }
    return true;
}

static bool button_from(const mf_jdoc_t *d, int o, mf_button_t *b)
{
    char cue[12];
    mf_cue_t k;
    int64_t v;

    memset(b, 0, sizeof(*b));
    if (o < 0 || d->tok[o].type != MF_J_OBJ || !mf_json_str(d, mf_json_get(d, o, "action"), b->action, sizeof(b->action)) || !id_ok(b->action)) {
        return false;
    }
    if (strcmp(b->action, "off") == 0) {
        return true;                    /* an action that is off carries nothing else */
    }
    if (!mf_json_str(d, mf_json_get(d, o, "cue"), cue, sizeof(cue)) || !mf_cue_from_name(cue, &k) || (k != MF_CUE_NONE && k != MF_CUE_MEMO_START && k != MF_CUE_ASK_START) ||
        !mf_json_bool(d, mf_json_get(d, o, "listen_after_reply"), &b->listen_after_reply) || !get_int(d, o, "silence_end_ms", 0, MF_SILENCE_END_MS_MAX, &v) ||
        (v != 0 && v < MF_SILENCE_END_MS_MIN)) {
        return false;
    }
    b->cue = (uint8_t)k;
    b->silence_end_ms = (uint16_t)v;
    return true;
}

static bool buttons_from(const mf_jdoc_t *d, int o, mf_buttons_t *b)
{
    int64_t v = MF_TAP_WINDOW_MS_DEFAULT;

    memset(b, 0, sizeof(*b));
    if (o < 0 || d->tok[o].type != MF_J_OBJ) {
        return false;
    }
    if (mf_json_get(d, o, "tap_window_ms") >= 0 && !get_int(d, o, "tap_window_ms", MF_TAP_WINDOW_MS_MIN, MF_TAP_WINDOW_MS_MAX, &v)) {
        return false;
    }
    b->present = true;
    b->tap_window_ms = (uint16_t)v;
    for (int i = 0; i < MF_PRESSES; i++) {
        if (!button_from(d, mf_json_get(d, o, PRESS[i]), &b->press[i])) {
            return false;
        }
    }
    return true;
}

static int policy_from(const mf_jdoc_t *d, int root, mf_policy_t *p)
{
    int64_t v;
    int o;
    mf_policy_t out;

    memset(&out, 0, sizeof(out));
    if (root < 0 || d->tok[root].type != MF_J_OBJ || !get_int(d, root, "protocol", 1, 1, &v) || !get_int(d, root, "version", 0, 0xFFFFFFFFll, &v)) {
        return -EINVAL;
    }
    out.version = (uint32_t)v;
    o = mf_json_get(d, root, "upload");
    if (!get_enum(d, o, "mode", UPLOAD, COUNT(UPLOAD), &out.upload.mode) || !get_int(d, o, "burst_minutes", 1, 1440, &v)) {
        return -EINVAL;
    }
    out.upload.burst_minutes = (uint16_t)v;
    o = mf_json_get(d, root, "advertising");
    if (!get_steps(d, mf_json_get(d, o, "steps"), out.adv.steps, &out.adv.nsteps) || !get_int(d, o, "fast_reset_s", 1, 65535, &v)) {
        return -EINVAL;
    }
    out.adv.fast_reset_s = (uint16_t)v;
    int s = mf_json_get(d, o, "sleep");

    if (!get_int(d, s, "on_s", 1, 65535, &v)) {
        return -EINVAL;
    }
    out.adv.sleep_on_s = (uint16_t)v;
    if (!get_int(d, s, "off_s", 1, 65535, &v)) {
        return -EINVAL;
    }
    out.adv.sleep_off_s = (uint16_t)v;
    if (!get_int(d, s, "interval_ms", 20, 10240, &v)) {
        return -EINVAL;
    }
    out.adv.sleep_interval_ms = (uint16_t)v;
    o = mf_json_get(d, root, "detector");
    if (!get_enum(d, o, "mode", DETECT, COUNT(DETECT), &out.detector.mode)) {
        return -EINVAL;
    }
    if (!get_int(d, o, "threshold_db", 3, 30, &v)) {
        return -EINVAL;
    }
    out.detector.threshold_db = (uint8_t)v;
    if (!get_int(d, o, "hangover_s", 1, 60, &v)) {
        return -EINVAL;
    }
    out.detector.hangover_s = (uint8_t)v;
    if (!get_int(d, o, "preroll_s", 1, 5, &v)) {
        return -EINVAL;
    }
    out.detector.preroll_s = (uint8_t)v;
    o = mf_json_get(d, root, "storage");
    if (!get_int(d, o, "warn_pct", 50, 99, &v)) {
        return -EINVAL;
    }
    out.storage.warn_pct = (uint8_t)v;
    if (!get_int(d, o, "full_pct", 51, 100, &v)) {
        return -EINVAL;
    }
    out.storage.full_pct = (uint8_t)v;
    if (!get_enum(d, o, "on_full", ON_FULL, COUNT(ON_FULL), &out.storage.on_full)) {
        return -EINVAL;
    }
    o = mf_json_get(d, root, "ptt");
    int g = mf_json_get(d, o, "gesture");

    if (mf_json_streq(d, g, "tap_tap")) {
        out.ptt.gesture = MF_MEMO_GESTURE_TAP;
    } else if (mf_json_streq(d, g, "hold")) {
        out.ptt.gesture = MF_MEMO_GESTURE_PTT;
    } else {
        return -EINVAL;
    }
    if (!get_int(d, o, "max_s", 10, 120, &v)) {
        return -EINVAL;
    }
    out.ptt.max_s = (uint8_t)v;
    if (!get_int(d, o, "context_window_s", 0, 3600, &v)) {
        return -EINVAL;
    }
    out.ptt.context_window_s = (uint16_t)v;
    if (!get_int(d, o, "discard_without_speech_s", 1, 30, &v)) {
        return -EINVAL;
    }
    out.ptt.discard_without_speech_s = (uint8_t)v;
    if (!get_steps(d, mf_json_get(d, o, "priority_advertising"), out.ptt.priority, &out.ptt.npriority)) {
        return -EINVAL;
    }
    o = mf_json_get(d, root, "buttons");
    if (o >= 0) {
        if (!buttons_from(d, o, &out.buttons)) {
            return -EINVAL;
        }
    } else {
        out.buttons = DEFAULT_BUTTONS;          /* rules from a server that does not know buttons yet: the default map is in force, and the text of the rules has no block */
    }
    *p = out;
    return 0;
}

int mf_policy_parse(const char *json, int len, mf_policy_t *out)
{
    mf_jtok_t tok[TOKENS];
    mf_jdoc_t d;

    if (mf_json_parse(&d, json, (size_t)len, tok, TOKENS) < 0) {
        return -EINVAL;
    }
    return policy_from(&d, 0, out);
}

/* ---------------------------------------------------------------- commands */

static int segrefs(const mf_jdoc_t *d, int arr, mf_cmd_t *c)
{
    if (arr < 0 || d->tok[arr].type != MF_J_ARR || d->tok[arr].size < 1 || d->tok[arr].size > MF_CMD_MAX_REFS) {
        return -EINVAL;
    }
    for (int e = mf_json_first(d, arr); e >= 0 && e < d->tok[arr].next; e = d->tok[e].next) {
        char id[MF_ID_MAX];
        mf_segref_t *r = &c->refs[c->nrefs];
        int sq = mf_json_get(d, e, "seqs");

        if (!mf_json_str(d, mf_json_get(d, e, "recording_id"), id, sizeof(id)) || !mf_rec_parse(id, &r->rec) || sq < 0 ||
            d->tok[sq].type != MF_J_ARR || d->tok[sq].size < 1 || d->tok[sq].size > MF_CMD_MAX_SEQS) {
            return -EINVAL;
        }
        for (int q = mf_json_first(d, sq); q >= 0 && q < d->tok[sq].next; q = d->tok[q].next) {
            int64_t v;

            if (!mf_json_int(d, q, &v) || v < 0 || v > 0xFFFFFFFFll) {
                return -EINVAL;
            }
            r->seqs[r->nseq++] = (uint32_t)v;
        }
        c->nrefs++;
    }
    return 0;
}

int mf_cmd_parse(const char *json, int len, mf_cmd_t *out)
{
    mf_jtok_t tok[TOKENS];
    mf_jdoc_t d;
    static const char *const REASONS[] = {"connect", "burst", "live", "manual"};
    mf_cmd_t *c = out;
    int64_t v;
    int k, r;

    memset(c, 0, sizeof(*c));
    if (mf_json_parse(&d, json, (size_t)len, tok, TOKENS) < 0 || d.tok[0].type != MF_J_OBJ) {
        return -EINVAL;
    }
    k = index_of(&d, mf_json_get(&d, 0, "cmd"), CMD_NAMES, COUNT(CMD_NAMES));
    if (k < 0) {
        return -ENOSYS;
    }
    c->kind = (uint8_t)(k + 1);
    switch (c->kind) {
    case MF_CMD_CONFIRM:
    case MF_CMD_MARK_SENT:
        return segrefs(&d, mf_json_get(&d, 0, "segments"), c);
    case MF_CMD_ACK_PRIORITY: {
        int arr = mf_json_get(&d, 0, "recording_ids");

        if (arr < 0 || d.tok[arr].type != MF_J_ARR || d.tok[arr].size < 1 || d.tok[arr].size > (int)(sizeof(c->recs) / sizeof(c->recs[0]))) {
            return -EINVAL;
        }
        for (int e = mf_json_first(&d, arr); e >= 0 && e < d.tok[arr].next; e = d.tok[e].next) {
            char id[MF_ID_MAX];

            if (!mf_json_str(&d, e, id, sizeof(id)) || !mf_rec_parse(id, &c->recs[c->nrecs])) {
                return -EINVAL;
            }
            c->nrecs++;
        }
        return 0;
    }
    case MF_CMD_SET_POLICY:
        return policy_from(&d, mf_json_get(&d, 0, "policy"), &c->policy);
    case MF_CMD_SET_ORDER: {
        int arr = mf_json_get(&d, 0, "relays");

        if (arr < 0 || d.tok[arr].type != MF_J_ARR || d.tok[arr].size > MF_MAX_RELAYS || !get_int(&d, 0, "version", 0, 0xFFFFFFFFll, &v)) {
            return -EINVAL;
        }
        c->order_version = (uint32_t)v;
        for (int e = mf_json_first(&d, arr); e >= 0 && e < d.tok[arr].next; e = d.tok[e].next) {
            if (!mf_json_str(&d, e, c->relays[c->nrelays], MF_RELAY_ID)) {
                return -EINVAL;
            }
            c->nrelays++;
        }
        return 0;
    }
    case MF_CMD_HANDOVER:
        if (!mf_json_str(&d, mf_json_get(&d, 0, "relay_id"), c->relays[0], MF_RELAY_ID)) {
            return -EINVAL;
        }
        c->nrelays = 1;
        return 0;
    case MF_CMD_RELEASE:
        return 0;
    case MF_CMD_SET_TIME:
        if (!get_int(&d, 0, "wall_ms", 0, INT64_MAX, &v)) {
            return -EINVAL;
        }
        c->wall_ms = (uint64_t)v;
        return 0;
    case MF_CMD_FORMAT_CARD:
    case MF_CMD_POWER_OFF: {
        bool b;

        r = mf_json_bool(&d, mf_json_get(&d, 0, "confirmed"), &b) && b ? 0 : -EINVAL;   /* only after the owner confirmed in the app */
        return r;
    }
    case MF_CMD_READ_SEGMENT: {
        char id[MF_ID_MAX];
        int64_t seq, offset, length, chunk, tag;

        if (!mf_json_str(&d, mf_json_get(&d, 0, "recording_id"), id, sizeof(id)) || !mf_rec_parse(id, &c->read.rec) ||
            !get_int(&d, 0, "seq", 0, 0xFFFFFFFFll, &seq) || !get_int(&d, 0, "offset", 0, 0xFFFFFFFFll, &offset) ||
            !get_int(&d, 0, "length", 1, MF_XFER_RANGE_MAX, &length) || !get_int(&d, 0, "chunk", MF_XFER_CHUNK_MIN, MF_XFER_CHUNK_MAX, &chunk) ||
            !get_int(&d, 0, "tag", 0, 0xFFFF, &tag)) {
            return -EINVAL;
        }
        c->read.seq = (uint32_t)seq;
        c->read.offset = (uint32_t)offset;
        c->read.length = (uint32_t)length;
        c->read.chunk = (uint16_t)chunk;
        c->read.tag = (uint16_t)tag;
        return 0;
    }
    case MF_CMD_OFFER: {
        int64_t start, tag;
        int why = index_of(&d, mf_json_get(&d, 0, "reason"), REASONS, COUNT(REASONS));

        if (why < 0 || !get_int(&d, 0, "start", 0, 255, &start) || !get_int(&d, 0, "tag", 0, 0xFFFF, &tag)) {
            return -EINVAL;
        }
        c->offer.reason = (uint8_t)why;
        c->offer.start = (uint32_t)start;
        c->offer.tag = (uint16_t)tag;
        return 0;
    }
    case MF_CMD_CAPTURE: {
        char id[MF_ID_MAX];
        bool on;

        if (!mf_json_bool(&d, mf_json_get(&d, 0, "on"), &on)) {
            return -EINVAL;
        }
        c->capture.on = on;
        if (!on) {
            return 0;                       /* a stop needs no more than that */
        }
        /* a start names the recording the server chose and a longest length that fits the schema (the relay clamped it to the rules' priority_max_min) */
        if (!mf_json_str(&d, mf_json_get(&d, 0, "recording_id"), id, sizeof(id)) || !mf_rec_parse(id, &c->capture.rec) || c->capture.rec == 0 ||
            !get_int(&d, 0, "max_s", 1, MF_CAPTURE_MAX_S, &v)) {
            return -EINVAL;
        }
        c->capture.max_s = (uint32_t)v;
        return 0;
    }
    case MF_CMD_UNPAIR: {
        bool b;

        return mf_json_bool(&d, mf_json_get(&d, 0, "confirmed"), &b) && b ? 0 : -EINVAL;
    }
    case MF_CMD_FORGET_PHONE:
        return 0;
    case MF_CMD_SET_VIEWER: {
        char text[MF_B64U_LEN(65) + 2];

        if (!mf_json_str(&d, mf_json_get(&d, 0, "pub"), text, sizeof(text)) || mf_b64u_decode(text, strlen(text), c->viewer_pub, sizeof(c->viewer_pub)) != 65 ||
            c->viewer_pub[0] != 0x04) {
            return -EINVAL;
        }
        return 0;
    }
    case MF_CMD_UPDATE_MODE: {
        char target[8];
        bool b;

        /* only after the owner confirmed in the app, and only for a door that exists: "usb" or "ble" */
        if (!mf_json_bool(&d, mf_json_get(&d, 0, "confirmed"), &b) || !b || !mf_json_str(&d, mf_json_get(&d, 0, "target"), target, sizeof(target))) {
            return -EINVAL;
        }
        c->update_target = (uint8_t)mf_update_target_parse(target);
        if (c->update_target == MF_UPDATE_NONE) {
            return -EINVAL;
        }
        /* the gate (docs/ota-ble.md): the image the server approved, and a floor to keep. A missing or bad hash is not a parse error: the recorder answers "no_hash". */
        memset(&c->update, 0, sizeof(c->update));
        {
            char hex[72];
            mf_ver_t ver;

            c->update.has_sha = mf_json_str(&d, mf_json_get(&d, 0, "sha256"), hex, sizeof(hex)) && mf_hex32(hex, c->update.sha);
            if (mf_json_get(&d, 0, "min_version") >= 0 &&
                (!mf_json_str(&d, mf_json_get(&d, 0, "min_version"), c->update.min_version, sizeof(c->update.min_version)) || !mf_ver_parse(c->update.min_version, &ver))) {
                return -EINVAL;
            }
        }
        return 0;
    }
    case MF_CMD_CUE: {
        char name[20];
        mf_cue_t ck;

        /* only the cues a relay may ask for: the start and end cues belong to the device's own button handling */
        if (!mf_json_str(&d, mf_json_get(&d, 0, "kind"), name, sizeof(name)) || !mf_cue_from_name(name, &ck) || !mf_cue_relay_may_ask(ck)) {
            return -EINVAL;
        }
        c->cue = (uint8_t)ck;
        return 0;
    }
    case MF_CMD_LISTEN: {
        if (!mf_json_str(&d, mf_json_get(&d, 0, "thread_id"), c->listen.thread_id, sizeof(c->listen.thread_id)) || !id_ok(c->listen.thread_id) ||
            !get_int(&d, 0, "wait_s", 1, 30, &v)) {
            return -EINVAL;
        }
        c->listen.wait_s = (uint8_t)v;
        if (mf_json_get(&d, 0, "action") >= 0) {
            if (!mf_json_str(&d, mf_json_get(&d, 0, "action"), c->listen.action, sizeof(c->listen.action)) || !id_ok(c->listen.action) || strcmp(c->listen.action, "off") == 0) {
                return -EINVAL;
            }
        } else {
            strcpy(c->listen.action, "ask");
        }
        if (mf_json_get(&d, 0, "turn") >= 0) {
            if (!get_int(&d, 0, "turn", 1, 0xFFFF, &v)) {
                return -EINVAL;
            }
            c->listen.turn = (uint16_t)v;
        }
        return 0;
    }
    default:
        return -ENOSYS;
    }
}

const char *mf_cmd_name(uint8_t kind)
{
    return kind >= 1 && kind <= COUNT(CMD_NAMES) ? CMD_NAMES[kind - 1] : "";
}

/* ---------------------------------------------------------------- writing */

static void jsteps(mf_jw_t *w, const mf_adv_step_t *s, int n)
{
    mf_jw_arr(w);
    for (int i = 0; i < n; i++) {
        mf_jw_obj(w);
        mf_jw_key(w, "interval_ms");
        mf_jw_u64(w, s[i].interval_ms);
        mf_jw_key(w, "until_s");
        mf_jw_u64(w, s[i].until_s);
        mf_jw_end_obj(w);
    }
    mf_jw_end_arr(w);
}

static void jstamp(mf_jw_t *w, const char *key, const mf_stamp_t *t)
{
    mf_jw_key(w, key);
    mf_jw_obj(w);
    mf_jw_key(w, "clock_ms");
    mf_jw_u64(w, t->clock_ms);
    mf_jw_key(w, "mono_ms");
    mf_jw_u64(w, t->mono_ms);
    mf_jw_end_obj(w);
}

static void jpolicy(mf_jw_t *w, const mf_policy_t *p)
{
    mf_jw_obj(w);
    mf_jw_key(w, "advertising");
    mf_jw_obj(w);
    mf_jw_key(w, "fast_reset_s");
    mf_jw_u64(w, p->adv.fast_reset_s);
    mf_jw_key(w, "sleep");
    mf_jw_obj(w);
    mf_jw_key(w, "interval_ms");
    mf_jw_u64(w, p->adv.sleep_interval_ms);
    mf_jw_key(w, "off_s");
    mf_jw_u64(w, p->adv.sleep_off_s);
    mf_jw_key(w, "on_s");
    mf_jw_u64(w, p->adv.sleep_on_s);
    mf_jw_end_obj(w);
    mf_jw_key(w, "steps");
    jsteps(w, p->adv.steps, p->adv.nsteps);
    mf_jw_end_obj(w);
    if (p->buttons.present) {
        const mf_buttons_t *b = &p->buttons;

        mf_jw_key(w, "buttons");
        mf_jw_obj(w);
        for (int i = 0; i < MF_PRESSES; i++) {
            static const int ORDER[MF_PRESSES] = {MF_PRESS_DOUBLE - 1, MF_PRESS_HOLD - 1, MF_PRESS_SINGLE - 1, MF_PRESS_TRIPLE - 1};   /* the keys in sorted order, with tap_window_ms between single and triple */
            const mf_button_t *k;

            if (i == 3) {
                mf_jw_key(w, "tap_window_ms");
                mf_jw_u64(w, b->tap_window_ms);
            }
            k = &b->press[ORDER[i]];
            mf_jw_key(w, PRESS[ORDER[i]]);
            mf_jw_obj(w);
            mf_jw_key(w, "action");
            mf_jw_str(w, k->action);
            if (!mf_button_is_off(k)) {
                mf_jw_key(w, "cue");
                mf_jw_str(w, mf_cue_name((mf_cue_t)k->cue));
                mf_jw_key(w, "listen_after_reply");
                mf_jw_bool(w, k->listen_after_reply);
                mf_jw_key(w, "silence_end_ms");
                mf_jw_u64(w, k->silence_end_ms);
            }
            mf_jw_end_obj(w);
        }
        mf_jw_end_obj(w);
    }
    mf_jw_key(w, "detector");
    mf_jw_obj(w);
    mf_jw_key(w, "hangover_s");
    mf_jw_u64(w, p->detector.hangover_s);
    mf_jw_key(w, "mode");
    mf_jw_str(w, DETECT[p->detector.mode]);
    mf_jw_key(w, "preroll_s");
    mf_jw_u64(w, p->detector.preroll_s);
    mf_jw_key(w, "threshold_db");
    mf_jw_u64(w, p->detector.threshold_db);
    mf_jw_end_obj(w);
    mf_jw_key(w, "protocol");
    mf_jw_u64(w, MF_PROTOCOL);
    mf_jw_key(w, "ptt");
    mf_jw_obj(w);
    mf_jw_key(w, "context_window_s");
    mf_jw_u64(w, p->ptt.context_window_s);
    mf_jw_key(w, "discard_without_speech_s");
    mf_jw_u64(w, p->ptt.discard_without_speech_s);
    mf_jw_key(w, "gesture");
    mf_jw_str(w, p->ptt.gesture == MF_MEMO_GESTURE_PTT ? "hold" : "tap_tap");
    mf_jw_key(w, "max_s");
    mf_jw_u64(w, p->ptt.max_s);
    mf_jw_key(w, "priority_advertising");
    jsteps(w, p->ptt.priority, p->ptt.npriority);
    mf_jw_end_obj(w);
    mf_jw_key(w, "storage");
    mf_jw_obj(w);
    mf_jw_key(w, "full_pct");
    mf_jw_u64(w, p->storage.full_pct);
    mf_jw_key(w, "on_full");
    mf_jw_str(w, ON_FULL[p->storage.on_full]);
    mf_jw_key(w, "warn_pct");
    mf_jw_u64(w, p->storage.warn_pct);
    mf_jw_end_obj(w);
    mf_jw_key(w, "upload");
    mf_jw_obj(w);
    mf_jw_key(w, "burst_minutes");
    mf_jw_u64(w, p->upload.burst_minutes);
    mf_jw_key(w, "mode");
    mf_jw_str(w, UPLOAD[p->upload.mode]);
    mf_jw_end_obj(w);
    mf_jw_key(w, "version");
    mf_jw_u64(w, p->version);
    mf_jw_end_obj(w);
}

int mf_policy_json(const mf_policy_t *p, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    jpolicy(&w, p);
    return mf_jw_done(&w);
}

static bool health_present(const mf_capability_t *c)
{
    return c->health.mode != 0 || c->health.faults != 0 || c->health.crash_reason != 0;
}

/* The `health` entry of `clusters`. Every value is a number, a boolean or a string, with the key names the first protocol allows, so that a server that knows nothing of
 * it accepts the record. The keys are in sorted order, like all the others. */
static void jhealth(mf_jw_t *w, const mf_capability_t *c)
{
    const unsigned reason = c->health.crash_reason;
    char faults[MF_FAULTS * 8];
    char pc[9];
    size_t n = 0;

    faults[0] = '\0';
    for (unsigned i = 0; i < MF_FAULTS; i++) {
        if (c->health.faults & (1u << i)) {
            n += (size_t)snprintf(faults + n, sizeof(faults) - n, "%s%s", n ? " " : "", mf_fault_name(i));
        }
    }
    mf_jw_key(w, "health");
    mf_jw_obj(w);
    if (reason != 0) {
        mf_jw_key(w, "crash_count");
        mf_jw_u64(w, c->health.crash_total);
        if (c->health.crash_pc != 0) {
            snprintf(pc, sizeof(pc), "%08x", (unsigned)c->health.crash_pc);
            mf_jw_key(w, "crash_pc");
            mf_jw_str(w, pc);
        }
        mf_jw_key(w, "crash_reason");
        mf_jw_str(w, mf_crash_reason_name(reason));
        if (c->health.crash_run != 0) {
            mf_jw_key(w, "crash_run");
            mf_jw_u64(w, c->health.crash_run);
        }
        if (c->health.crash_stage != 0) {
            mf_jw_key(w, "crash_stage");
            mf_jw_str(w, mf_stage_name(c->health.crash_stage));
        }
        if (c->health.crash_task != 0) {
            mf_jw_key(w, "crash_task");
            mf_jw_str(w, mf_task_name(c->health.crash_task));
        }
        if (c->health.crash_up_s != 0) {
            mf_jw_key(w, "crash_up_s");
            mf_jw_u64(w, c->health.crash_up_s);
        }
    }
    if (faults[0]) {
        mf_jw_key(w, "faults");
        mf_jw_str(w, faults);
    }
    if (c->health.mode != 0) {
        mf_jw_key(w, "mode");
        mf_jw_str(w, mf_boot_mode_name((mf_boot_mode_t)c->health.mode));
    }
    mf_jw_end_obj(w);
}

int mf_capability_json(const mf_capability_t *c, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "battery_sensing");
    mf_jw_bool(&w, c->battery_sensing);
    mf_jw_key(&w, "board");
    mf_jw_str(&w, c->board);
    if (c->boot_cause[0]) {
        mf_jw_key(&w, "boot_reason");
        mf_jw_obj(&w);
        mf_jw_key(&w, "cause");
        mf_jw_str(&w, c->boot_cause);
        if (c->boot_count) {
            mf_jw_key(&w, "count");
            mf_jw_u64(&w, c->boot_count);
        }
        if (c->boot_stuck) {
            mf_jw_key(&w, "stuck");
            mf_jw_arr(&w);
            for (unsigned i = 0; i < 8; i++) {
                if (c->boot_stuck & (1u << i)) {
                    mf_jw_str(&w, i == 0 ? "app" : i == 1 ? "audio" : "other");
                }
            }
            mf_jw_end_arr(&w);
        }
        mf_jw_end_obj(&w);
    }
    mf_jw_key(&w, "buttons");
    mf_jw_u64(&w, c->buttons);
    /* what a server can ask this device to capture (docs/protocol-capture.md), so it can offer the input in its picker */
    mf_jw_key(&w, "capture");
    mf_jw_obj(&w);
    mf_jw_key(&w, "command");
    mf_jw_bool(&w, true);
    mf_jw_key(&w, "inputs");
    mf_jw_arr(&w);
    mf_jw_obj(&w);
    mf_jw_key(&w, "channels");
    mf_jw_u64(&w, MF_CAPTURE_CHANNELS);
    mf_jw_key(&w, "id");
    mf_jw_str(&w, "mic");
    mf_jw_key(&w, "kind");
    mf_jw_str(&w, "mic");
    mf_jw_key(&w, "rate");
    mf_jw_u64(&w, MF_CAPTURE_RATE);
    mf_jw_end_obj(&w);
    mf_jw_end_arr(&w);
    mf_jw_key(&w, "max_s");
    mf_jw_u64(&w, MF_CAPTURE_MAX_S);
    mf_jw_end_obj(&w);
    if (c->profile[0] || health_present(c)) {
        /* docs/profiles.md: only the live values that the profile file cannot know */
        mf_jw_key(&w, "clusters");
        mf_jw_obj(&w);
        if (c->profile[0] && c->camera_present) {
            mf_jw_key(&w, "camera");
            mf_jw_obj(&w);
            mf_jw_key(&w, "on");
            mf_jw_bool(&w, c->camera_on);
            mf_jw_end_obj(&w);
        }
        if (health_present(c)) {
            jhealth(&w, c);
        }
        if (c->profile[0]) {
            mf_jw_key(&w, "runtime");
            mf_jw_obj(&w);
            mf_jw_key(&w, "free_app");
            mf_jw_u64(&w, c->free_app);
            mf_jw_key(&w, "rev");
            mf_jw_u64(&w, c->runtime_rev);
            mf_jw_end_obj(&w);
        }
        mf_jw_end_obj(&w);
    }
    mf_jw_key(&w, "device_id");
    mf_jw_str(&w, c->device_id);
    if (c->fw_floor[0]) {
        mf_jw_key(&w, "fw_floor");
        mf_jw_str(&w, c->fw_floor);
    }
    mf_jw_key(&w, "fw_version");
    mf_jw_str(&w, c->fw_version);
    if (c->image_sha256[0]) {
        mf_jw_key(&w, "image_sha256");
        mf_jw_str(&w, c->image_sha256);
    }
    mf_jw_key(&w, "mic");
    mf_jw_obj(&w);
    mf_jw_key(&w, "hw_wake");
    mf_jw_bool(&w, c->mic.hw_wake);
    mf_jw_key(&w, "kind");
    mf_jw_str(&w, MIC[c->mic.kind]);
    mf_jw_end_obj(&w);
    mf_jw_key(&w, "model");
    mf_jw_str(&w, c->model);
    mf_jw_key(&w, "motion");
    mf_jw_bool(&w, c->motion);
    if (c->presses) {                      /* the press patterns the firmware reads, and what it can do to tell the owner something */
        mf_jw_key(&w, "outputs");
        mf_jw_arr(&w);
        if (c->outputs & MF_OUT_HAPTIC) {
            mf_jw_str(&w, "haptic");
        }
        if (c->outputs & MF_OUT_TONE) {
            mf_jw_str(&w, "tone");
        }
        if (c->outputs & MF_OUT_LED) {
            mf_jw_str(&w, "led");
        }
        mf_jw_end_arr(&w);
        mf_jw_key(&w, "presses");
        mf_jw_arr(&w);
        for (int i = 0; i < MF_PRESSES; i++) {
            if (c->presses & (1u << i)) {
                mf_jw_str(&w, PRESS[i]);
            }
        }
        mf_jw_end_arr(&w);
    }
    mf_jw_key(&w, "priority_classes");
    mf_jw_u64(&w, 3);
    if (c->profile[0]) {
        mf_jw_key(&w, "profile");
        mf_jw_str(&w, c->profile);
        if (c->profile_hash[0]) {
            mf_jw_key(&w, "profile_hash");
            mf_jw_str(&w, c->profile_hash);
        }
    }
    mf_jw_key(&w, "protocol");
    mf_jw_u64(&w, MF_PROTOCOL);
    mf_jw_key(&w, "ptt");
    mf_jw_obj(&w);
    mf_jw_key(&w, "gestures");
    mf_jw_arr(&w);
    if (c->ptt.gestures & MF_MEMO_GESTURE_TAP) {
        mf_jw_str(&w, "tap_tap");
    }
    if (c->ptt.gestures & MF_MEMO_GESTURE_PTT) {
        mf_jw_str(&w, "hold");
    }
    mf_jw_end_arr(&w);
    mf_jw_key(&w, "haptic");
    mf_jw_bool(&w, c->ptt.haptic);
    mf_jw_key(&w, "max_s");
    mf_jw_u64(&w, c->ptt.max_s);
    mf_jw_end_obj(&w);
    mf_jw_key(&w, "ram_tier");
    mf_jw_str(&w, RAM[c->ram_tier]);
    mf_jw_key(&w, "storage");
    mf_jw_obj(&w);
    mf_jw_key(&w, "bytes");
    mf_jw_u64(&w, c->storage.bytes);
    mf_jw_key(&w, "card_detect");
    mf_jw_bool(&w, c->storage.card_detect);
    mf_jw_key(&w, "hours");
    mf_jw_u64(&w, c->storage.bytes / MF_BYTES_PER_HOUR);
    mf_jw_key(&w, "kind");
    mf_jw_str(&w, STORAGE_KIND[c->storage.kind]);
    mf_jw_key(&w, "removable");
    mf_jw_bool(&w, c->storage.removable);
    mf_jw_end_obj(&w);
    if (c->update[0]) {
        mf_jw_key(&w, "update");
        mf_jw_obj(&w);
        mf_jw_key(&w, "state");
        mf_jw_str(&w, c->update);
        if (c->update_version[0]) {
            mf_jw_key(&w, "version");
            mf_jw_str(&w, c->update_version);
        }
        mf_jw_end_obj(&w);
    }
    mf_jw_key(&w, "wifi");
    mf_jw_bool(&w, c->wifi);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

static void rec_id(char out[16], uint32_t rec)
{
    snprintf(out, 16, "r%u", (unsigned)rec);
}

/* The members of a segment index entry as an object, keys sorted. A segment record (`device_id` given) carries the protocol and device id; an
 * offer entry (`device_id` NULL) carries the size instead (the link already says which device). */
static void jsegment(mf_jw_t *w, const char *device_id, const mf_seg_t *g)
{
    char id[16], hex[65];

    mf_sha256_hex(g->sha256, hex);
    mf_jw_obj(w);
    if (g->voice.action[0]) {                          /* the action id the button map gave the press */
        mf_jw_key(w, "action");
        mf_jw_str(w, g->voice.action);
    }
    mf_jw_key(w, "class");
    mf_jw_str(w, CLASS[g->klass]);
    if (g->context_for) {
        mf_jw_key(w, "context_for");
        rec_id(id, g->context_for);
        mf_jw_str(w, id);
    }
    if (g->voice.nmarks) {                             /* cues that played while it was open: the server cuts them out before ASR */
        mf_jw_key(w, "cue_marks");
        mf_jw_arr(w);
        for (unsigned i = 0; i < g->voice.nmarks && i < MF_CUE_MARKS; i++) {
            mf_jw_obj(w);
            mf_jw_key(w, "at_ms");
            mf_jw_u64(w, g->voice.marks[i].at_ms);
            mf_jw_key(w, "len_ms");
            mf_jw_u64(w, g->voice.marks[i].len_ms);
            mf_jw_end_obj(w);
        }
        mf_jw_end_arr(w);
    }
    if (device_id) {
        mf_jw_key(w, "device_id");
        mf_jw_str(w, device_id);
    }
    mf_jw_key(w, "length_ms");
    mf_jw_u64(w, g->length_ms);
    mf_jw_key(w, "packets");
    mf_jw_u64(w, g->packets);
    if (g->voice.press >= MF_PRESS_SINGLE && g->voice.press <= MF_PRESS_HOLD) {
        mf_jw_key(w, "press");
        mf_jw_str(w, PRESS[g->voice.press - 1]);
    }
    if (device_id) {
        mf_jw_key(w, "protocol");
        mf_jw_u64(w, MF_PROTOCOL);
    }
    if (g->flags & MF_SEGF_HAS_MEMO) {
        jstamp(w, "ptt_pressed_at", &g->pressed);
        jstamp(w, "ptt_released_at", &g->released);
    }
    if (g->flags & MF_SEGF_HAS_SPAN) {
        mf_jw_key(w, "ptt_span");
        mf_jw_obj(w);
        mf_jw_key(w, "end_ms");
        mf_jw_u64(w, g->span_end_ms);
        mf_jw_key(w, "start_ms");
        mf_jw_u64(w, g->span_start_ms);
        mf_jw_end_obj(w);
    }
    mf_jw_key(w, "recording_id");
    rec_id(id, g->rec);
    mf_jw_str(w, id);
    mf_jw_key(w, "seq");
    mf_jw_u64(w, g->seq);
    mf_jw_key(w, "sha256");
    mf_jw_str(w, hex);
    if (!device_id) {
        mf_jw_key(w, "size");
        mf_jw_u64(w, g->length_bytes);
    }
    jstamp(w, "start", &g->start);
    mf_jw_key(w, "state");
    mf_jw_str(w, SEG_STATE[g->state]);
    if (g->voice.thread_id[0]) {                       /* a turn of a conversation (the `listen` command named the thread) */
        mf_jw_key(w, "thread_id");
        mf_jw_str(w, g->voice.thread_id);
        if (g->voice.turn) {
            mf_jw_key(w, "turn");
            mf_jw_u64(w, g->voice.turn);
        }
    }
    if (g->flags & MF_SEGF_HAS_ANCHOR) {
        mf_jw_key(w, "wall_start_ms");
        mf_jw_u64(w, g->wall_start_ms);
    }
    mf_jw_end_obj(w);
}

int mf_segment_json(const char *device_id, const mf_seg_t *g, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    jsegment(&w, device_id, g);
    return mf_jw_done(&w);
}

int mf_note_offer_json(uint16_t tag, uint32_t start, uint32_t total, const mf_seg_t *page, int npage, char *buf, int cap)
{
    mf_jw_t w;

    if (npage < 0 || npage > MF_OFFER_PAGE) {
        return -1;
    }
    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "offer");
    mf_jw_key(&w, "segments");
    mf_jw_arr(&w);
    for (int i = 0; i < npage; i++) {
        jsegment(&w, NULL, &page[i]);
    }
    mf_jw_end_arr(&w);
    mf_jw_key(&w, "start");
    mf_jw_u64(&w, start);
    mf_jw_key(&w, "tag");
    mf_jw_u64(&w, tag);
    mf_jw_key(&w, "total");
    mf_jw_u64(&w, total);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_status_json(const char *device_id, const mf_status_t *s, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "adv_phase");
    mf_jw_str(&w, PHASE[s->adv_phase]);
    jstamp(&w, "at", &s->at);
    mf_jw_key(&w, "battery_pct");
    mf_jw_u64(&w, s->battery_pct);
    if (s->capture) {                      /* only while a commanded capture runs, so an idle status is the shared fixture byte for byte */
        char id[16];

        mf_jw_key(&w, "capture");
        mf_jw_obj(&w);
        mf_jw_key(&w, "elapsed_s");
        mf_jw_u64(&w, s->capture_elapsed_s);
        mf_jw_key(&w, "max_s");
        mf_jw_u64(&w, s->capture_max_s);
        mf_jw_key(&w, "recording_id");
        rec_id(id, s->capture_rec);
        mf_jw_str(&w, id);
        mf_jw_end_obj(&w);
    }
    mf_jw_key(&w, "charging");
    mf_jw_bool(&w, s->charging);
    mf_jw_key(&w, "device_id");
    mf_jw_str(&w, device_id);
    mf_jw_key(&w, "pending");
    mf_jw_obj(&w);
    mf_jw_key(&w, "context");
    mf_jw_u64(&w, s->pending_context);
    mf_jw_key(&w, "instruction");
    mf_jw_u64(&w, s->pending_instruction);
    if (s->has_oldest) {
        jstamp(&w, "oldest_instruction_at", &s->oldest_instruction_at);
    }
    mf_jw_end_obj(&w);
    mf_jw_key(&w, "policy_version");
    mf_jw_u64(&w, s->policy_version);
    mf_jw_key(&w, "protocol");
    mf_jw_u64(&w, MF_PROTOCOL);
    mf_jw_key(&w, "recording");
    mf_jw_bool(&w, s->recording);
    mf_jw_key(&w, "storage");
    mf_jw_obj(&w);
    mf_jw_key(&w, "lost_unconfirmed");
    mf_jw_u64(&w, s->storage.lost);
    mf_jw_key(&w, "state");
    mf_jw_str(&w, STORE_STATE[s->storage.state]);
    mf_jw_key(&w, "total_bytes");
    mf_jw_u64(&w, s->storage.total_bytes);
    mf_jw_key(&w, "unconfirmed");
    mf_jw_u64(&w, s->storage.unconfirmed);
    mf_jw_key(&w, "used_bytes");
    mf_jw_u64(&w, s->storage.used_bytes);
    mf_jw_key(&w, "worst_stall_ms");
    mf_jw_u64(&w, s->storage.worst_io_stall_ms);
    mf_jw_end_obj(&w);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_priority_ready_json(uint32_t rec, const uint32_t *segs, int nsegs, char *buf, int cap)
{
    mf_jw_t w;
    char id[16];

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "priority_ready");
    mf_jw_key(&w, "recording_id");
    rec_id(id, rec);
    mf_jw_str(&w, id);
    mf_jw_key(&w, "segments");
    mf_jw_arr(&w);
    for (int i = 0; i < nsegs; i++) {
        mf_jw_u64(&w, segs[i]);
    }
    mf_jw_end_arr(&w);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_lost_json(uint32_t rec, const uint32_t *seqs, int n, char *buf, int cap)
{
    mf_jw_t w;
    char id[16];

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "lost");
    mf_jw_key(&w, "recording_id");
    rec_id(id, rec);
    mf_jw_str(&w, id);
    mf_jw_key(&w, "seqs");
    mf_jw_arr(&w);
    for (int i = 0; i < n; i++) {
        mf_jw_u64(&w, seqs[i]);
    }
    mf_jw_end_arr(&w);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_segment_read_json(uint32_t rec, uint32_t seq, uint16_t tag, uint32_t size, uint32_t offset, uint32_t length, int status, char *buf, int cap)
{
    static const char *const STATUS[] = {"ok", "gone", "not_closed", "bad_range"};
    mf_jw_t w;
    char id[16];

    if (status < 0 || status >= COUNT(STATUS)) {
        return -1;
    }
    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "length");
    mf_jw_u64(&w, status == MF_READ_OK ? length : 0);
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "segment_read");
    mf_jw_key(&w, "offset");
    mf_jw_u64(&w, offset);
    mf_jw_key(&w, "recording_id");
    rec_id(id, rec);
    mf_jw_str(&w, id);
    mf_jw_key(&w, "seq");
    mf_jw_u64(&w, seq);
    mf_jw_key(&w, "size");
    mf_jw_u64(&w, size);
    mf_jw_key(&w, "status");
    mf_jw_str(&w, STATUS[status]);
    mf_jw_key(&w, "tag");
    mf_jw_u64(&w, tag);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_ack_json(int cmd_kind, const mf_segref_t *refs, int nrefs, char *buf, int cap)
{
    mf_jw_t w;
    char id[16];

    if (cmd_kind != MF_CMD_MARK_SENT && cmd_kind != MF_CMD_CONFIRM) {
        return -1;
    }
    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "cmd");
    mf_jw_str(&w, cmd_kind == MF_CMD_CONFIRM ? "confirm" : "mark_sent");
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "ack");
    mf_jw_key(&w, "segments");
    mf_jw_arr(&w);
    for (int i = 0; i < nrefs; i++) {
        mf_jw_obj(&w);
        mf_jw_key(&w, "recording_id");
        rec_id(id, refs[i].rec);
        mf_jw_str(&w, id);
        mf_jw_key(&w, "seqs");
        mf_jw_arr(&w);
        for (int k = 0; k < refs[i].nseq; k++) {
            mf_jw_u64(&w, refs[i].seqs[k]);
        }
        mf_jw_end_arr(&w);
        mf_jw_end_obj(&w);
    }
    mf_jw_end_arr(&w);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_cmd_ack_json(uint8_t cmd_kind, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "cmd");
    mf_jw_str(&w, mf_cmd_name(cmd_kind));
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "ack");
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_listen_json(const mf_listen_note_t *n, char *buf, int cap)
{
    mf_jw_t w;

    if (n->state >= COUNT(LISTEN_STATE) || n->reason >= COUNT(LISTEN_REASON)) {
        return -1;
    }
    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "cmd");
    mf_jw_str(&w, "listen");
    mf_jw_key(&w, "note");
    mf_jw_str(&w, LISTEN_STATE[n->state]);
    if (n->reason != MF_LISTEN_R_NONE) {
        mf_jw_key(&w, "reason");
        mf_jw_str(&w, LISTEN_REASON[n->reason]);
    }
    mf_jw_key(&w, "thread_id");
    mf_jw_str(&w, n->thread_id);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_cue_json(uint8_t cue, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "cmd");
    mf_jw_str(&w, "cue");
    mf_jw_key(&w, "kind");
    mf_jw_str(&w, mf_cue_name((mf_cue_t)cue));
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "ack");
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_update_json(uint8_t target, const char *refused_reason, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "cmd");
    mf_jw_str(&w, "update_mode");
    mf_jw_key(&w, "note");
    mf_jw_str(&w, refused_reason ? "refused" : "ack");
    if (refused_reason) {
        mf_jw_key(&w, "reason");
        mf_jw_str(&w, refused_reason);
    }
    mf_jw_key(&w, "target");
    mf_jw_str(&w, mf_update_target_name((mf_update_target_t)target));
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_unsigned_json(const char *name, const char *reason, char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "cmd");
    mf_jw_str(&w, name);
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "unsigned");
    mf_jw_key(&w, "reason");
    mf_jw_str(&w, reason);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_power_off_ack_json(char *buf, int cap)
{
    mf_jw_t w;

    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "cmd");
    mf_jw_str(&w, "power_off");
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "ack");
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_capture_json(const mf_capture_note_t *n, char *buf, int cap)
{
    static const char *const STATE[] = {"started", "stopped", "refused"};
    static const char *const WHY[] = {NULL, "owner", "max_length", "button", "low_battery", "storage_full", "storage_error", "no_storage", "power_off", "busy", "recording_id_in_use"};
    mf_jw_t w;
    char id[16];

    if (n->state >= COUNT(STATE) || n->reason >= COUNT(WHY)) {
        return -1;
    }
    mf_jw_init(&w, buf, (size_t)cap);
    mf_jw_obj(&w);
    mf_jw_key(&w, "by");
    mf_jw_str(&w, n->by_command ? "command" : "device");
    mf_jw_key(&w, "elapsed_s");
    mf_jw_u64(&w, n->elapsed_s);
    if (n->state == MF_CAPTURE_STARTED) {
        mf_jw_key(&w, "max_s");
        mf_jw_u64(&w, n->max_s);
    }
    mf_jw_key(&w, "note");
    mf_jw_str(&w, "capture");
    if (WHY[n->reason]) {
        mf_jw_key(&w, "reason");
        mf_jw_str(&w, WHY[n->reason]);
    }
    if (n->rec) {
        mf_jw_key(&w, "recording_id");
        rec_id(id, n->rec);
        mf_jw_str(&w, id);
    }
    mf_jw_key(&w, "state");
    mf_jw_str(&w, STATE[n->state]);
    mf_jw_end_obj(&w);
    return mf_jw_done(&w);
}

int mf_note_json(const mf_note_t *n, int64_t clock_offset_ms, char *buf, int cap)
{
    mf_jw_t w;
    const char *level = NULL;

    mf_jw_init(&w, buf, (size_t)cap);
    switch (n->kind) {
    case MF_NOTE_WARN: level = "warn"; break;
    case MF_NOTE_FULL: level = "full"; break;
    case MF_NOTE_NO_STORAGE: level = "no_storage"; break;
    case MF_NOTE_IO_ERROR: level = "io_error"; break;
    case MF_NOTE_FOREIGN: level = "foreign_card"; break;
    case MF_NOTE_BLANK: level = "blank_card"; break;
    default: break;
    }
    if (level) {
        mf_jw_obj(&w);
        mf_jw_key(&w, "level");
        mf_jw_str(&w, level);
        mf_jw_key(&w, "note");
        mf_jw_str(&w, "storage");
        mf_jw_key(&w, "used_pct");
        mf_jw_u64(&w, n->used_pct);
        mf_jw_end_obj(&w);
    } else if (n->kind == MF_NOTE_LOST) {
        return mf_note_lost_json(n->rec, &n->seq, 1, buf, cap);
    } else if (n->kind == MF_NOTE_GAP) {
        mf_stamp_t a = {.clock_ms = (uint64_t)((int64_t)n->from_mono_ms + clock_offset_ms), .mono_ms = n->from_mono_ms};
        mf_stamp_t b = {.clock_ms = (uint64_t)((int64_t)n->to_mono_ms + clock_offset_ms), .mono_ms = n->to_mono_ms};

        mf_jw_obj(&w);
        jstamp(&w, "end", &b);
        mf_jw_key(&w, "note");
        mf_jw_str(&w, "gap");
        jstamp(&w, "start", &a);
        mf_jw_end_obj(&w);
    } else {
        return -1;
    }
    return mf_jw_done(&w);
}
