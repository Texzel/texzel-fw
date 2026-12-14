/*
 * The device side of the relay protocol: what a relay can ask of a wearable and what the wearable offers back.
 *
 * It ties the storage core, the policy and the advertising schedule together and holds no hardware: time comes in as arguments, so the
 * same code runs on the host with a fake clock. The simulated wearable in texzel-server (tools/simdevice) is its twin, and the shared
 * fixtures keep the two honest.
 *
 *  - Deletion chain. mark_sent keeps the segment on the device; confirm is the server's confirmation relayed back and is the only thing
 *    that lets audio go (and then only in a batch, while charging when possible).
 *  - Upload policy. Immediate, in bursts, only while charging, manual. A memo and its context ignore it. Send order on any connection:
 *    memos oldest first, their context newest first, then the backlog oldest first.
 *  - Policy changes arrive with a relay and apply to the next recording; one in progress keeps its rules.
 *  - A pending memo switches advertising to the priority schedule until a relay acknowledges it (ack_priority).
 */
#ifndef MF_DEV_H
#define MF_DEV_H

#include "mf_adv.h"
#include "mf_proto.h"
#include "mf_xfer.h"

/* The order is that of the wire's OfferReason (connect, burst, live, manual). LIVE is a pull because a memo is pending or segments sealed: the
 * backlog goes only under the immediate policy, or the charging one while charging. */
typedef enum { MF_PULL_CONNECT = 0, MF_PULL_BURST, MF_PULL_LIVE, MF_PULL_MANUAL } mf_pull_t;

#define MF_DEV_PULL 48         /* most segments offered in one pull: 8 memos, 16 context, the rest backlog */

typedef struct {
    mf_store_t *store;
    mf_capability_t cap;
    mf_policy_t policy;            /* in force */
    mf_policy_t next_policy;       /* received, applied at the next recording */
    bool has_next;
    char held_by[MF_RELAY_ID];
    char relays[MF_MAX_RELAYS][MF_RELAY_ID];
    uint8_t nrelays;
    uint32_t order_version;
    bool seen_relay;
    uint64_t last_relay_ms;
    uint64_t boot_ms;
    bool has_reset;
    uint64_t reset_ms;
    bool memo_pending;             /* the priority schedule is running */
    uint64_t press_ms;
    int64_t clock_offset_ms;       /* wall minus monotonic, set by set_time */
    bool corrected;
    bool charging;
    uint8_t battery_pct;
    bool recording;
    bool pulled_once;
    uint64_t last_pull_ms;
    uint32_t pending_ready_rec;    /* a priority_ready notification waiting for the relay */
    uint32_t pending_ready_seq;
    bool has_ready;
    mf_seg_t cand[MF_DEV_PULL];    /* scratch for the send order */
    mf_xfer_t xfer;                /* the one read_segment in progress; a disconnect ends it */
    bool offer_due;                /* the burst decision of the last first page of an offer, and the tag it answered (-1 none) */
    int32_t offer_due_tag;
    struct {                       /* the answer to the last offer command, written by mf_dev_reply_json */
        mf_seg_t page[MF_OFFER_PAGE];
        int n;
        uint32_t start, total;
        uint16_t tag;
    } offer;
    const mf_kv_t *kv;             /* where the recording rules are kept across a reboot; NULL when the board has none */
    struct {                       /* the commanded capture, written by the recorder (core/mf_rec.h), read for the status */
        bool active;
        uint32_t rec, max_s;
        uint64_t start_ms;
    } capture;
    struct {                       /* what the recorder says to the relay on its own (a capture it ended): at most one, the latest */
        bool pending;
        mf_capture_note_t note;
    } capture_note;
    bool capturing;                /* an action capture is running (written by the recorder): the advertisement's rank byte says so */
    struct {                       /* a listen that ended on its own (timeout, a press): at most one, the latest */
        bool pending;
        mf_listen_note_t note;
    } listen_note;
} mf_dev_t;

void mf_dev_init(mf_dev_t *d, mf_store_t *store, const mf_capability_t *cap, uint64_t now_ms);

/* The recording rules survive a reboot (core/mf_settings.h). Give the device its persistent store, then restore: 0 when the last policy
 * the relay sent is in force again, -ENOENT when none was stored, -EBADMSG or -EINVAL when what was stored is damaged (the defaults stay,
 * and the next policy from a relay overwrites it). Every set_policy is written as it arrives, also when it waits for the next recording. */
void mf_dev_set_kv(mf_dev_t *d, const mf_kv_t *kv);
int mf_dev_restore(mf_dev_t *d);

/* The device's moments: speech, a button press, the charger, a full segment above 80%, motion. Back to fast advertising. */
void mf_dev_reset_event(mf_dev_t *d, uint64_t now_ms);
void mf_dev_set_charging(mf_dev_t *d, bool on, uint64_t now_ms);

/* A recording is starting: a policy received since the last one takes effect now. */
void mf_dev_recording_started(mf_dev_t *d);

/* A memo was closed (its segment is in the store). Starts the priority schedule and, on an open connection, asks the relay to pull. */
void mf_dev_memo_closed(mf_dev_t *d, const mf_seg_t *memo, uint64_t now_ms);

mf_adv_t mf_dev_adv(const mf_dev_t *d, uint64_t now_ms);

/* The holding relay's place in the relay order (0 is best), one past the list for a relay that is not in it, -1 when nothing holds the device. */
int mf_dev_holder_index(const mf_dev_t *d);
/* The advertisement's manufacturer data for what the device holds now (core/mf_adv.h): MF_ADV_MFG_LEN bytes into `out`, returns the length. */
int mf_dev_adv_mfg(mf_dev_t *d, uint8_t *out);

/* A relay connects: writes the capability record and the status (which carries `pending`). */
int mf_dev_connect(mf_dev_t *d, const char *relay_id, uint64_t now_ms, char *cap_json, int cap_cap, char *status_json, int status_cap);
void mf_dev_disconnect(mf_dev_t *d, uint64_t now_ms);
int mf_dev_status(mf_dev_t *d, uint64_t now_ms, char *buf, int cap);

/* What the device offers the relay now, in send order. Returns the count; each entry is a copy of the store's record. */
int mf_dev_pull(mf_dev_t *d, mf_pull_t reason, uint64_t now_ms, mf_seg_t *out, int max);

/* The offer request: the same list as mf_dev_pull gives, without taking it. Fills `page` with at most MF_OFFER_PAGE entries from index `start`,
 * sets `total`, returns the entries in the page. Only a first page (start 0) counts as a pull; the later pages of the same ask (same tag) reuse its
 * "was a burst due" decision, so a relay paging through the list sees one list although the first page moved the burst timer. */
int mf_dev_offer(mf_dev_t *d, mf_pull_t reason, uint16_t tag, uint32_t start, uint64_t now_ms, mf_seg_t *page, uint32_t *total);

/* Obey one command. 0, or a negative errno. */
int mf_dev_apply(mf_dev_t *d, const mf_cmd_t *c, uint64_t now_ms);

/* The device's answer to a command it just applied (`rc` is mf_dev_apply's result): the segment_read note for read_segment, the ack note for
 * mark_sent and confirm. Returns the length, or 0 when the command has no answer of its own (the status follows every command anyway). */
int mf_dev_reply_json(const mf_dev_t *d, const mf_cmd_t *c, int rc, char *buf, int cap);

/* The next chunk frame of the read in progress (core/mf_xfer.h): its length, 0 when the range is complete or none is running. */
int mf_dev_next_frame(mf_dev_t *d, uint8_t *buf, size_t cap);

/* The next notification for the relay as JSON, or 0 when there is none. */
int mf_dev_take_note_json(mf_dev_t *d, char *buf, int cap);

/* The send order as a pure function (shared with the tests): indexes of `segs` the device offers, in order. */
int mf_send_order(const mf_seg_t *segs, int n, const mf_policy_t *p, mf_pull_t reason, bool charging, bool burst_due, int *order);

#endif
