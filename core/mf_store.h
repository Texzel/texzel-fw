/*
 * Storage core: the segment ring, ring format version 2.
 *
 * WHAT IT IS
 *   Audio is written as numbered segments into a raw circular byte log (a lane). A segment has a state (new, sent, confirmed) and only a
 *   confirmed one may be deleted: the wearable keeps its copy until the server has confirmed the hash (the two copy deletion chain).
 *   Two lanes share the card. Lane 0 holds the always on recording (class normal, and context once a memo marks it). Lane 1 holds memos
 *   (class instruction). A memo is captured while the ambient recorder keeps running underneath, so the two are written at the same
 *   time and need separate logs. A full ambient lane never refuses a memo.
 *
 * ON THE CARD (512 byte sectors; every integer little endian, written by hand, no packed structs):
 *
 *   sector 0            format header (geometry, device id, format generation, crc)
 *   sectors 1..64       cursor log: 64 slots, highest valid seq wins on mount
 *   per lane, in order  table: `slots` entries, 2 sectors each (copy A and B), then the lane's data area
 *
 *   A segment entry is one sector, written to whichever of its two copies holds the older version, so a torn write can only damage the
 *   copy being written and the other still holds the previous state. The table and the data area are sized from the card when it is
 *   formatted (about 23,000 segments on a 64 GB card; the old format tracked 168).
 *
 * DURABILITY
 *   Audio bytes reach the card and are synced before a cursor claims them. A cursor is written after a sync. A torn cursor fails its crc
 *   and mount falls back to the previous slot, which claims less: the safe direction. A power loss therefore loses at most the open
 *   segment's audio since the last sync, never a closed segment and never a state change that was synced.
 *
 * WHAT IT NEVER DOES
 *   It never formats on its own. A blank or foreign card is reported and waits for the owner's confirmation (mf_store_format). A version 1
 *   ring is never wiped while it holds audio nobody synced (mf_store_upgrade_v1 refuses with -EBUSY).
 */
#ifndef MF_STORE_H
#define MF_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mf_hal.h"
#include "mf_seal.h"
#include "mf_sha256.h"

#define MF_LANE_AMBIENT 0u
#define MF_LANE_MEMO 1u
#define MF_LANES 2u

#define MF_CURSOR_SLOTS 64u
#define MF_PACKET_HEADER 4u       /* u16 length, u16 counter in front of every packet; 20 ms of audio each */
#define MF_PACKET_MS 20u
#define MF_MAX_PACKET 1024u

typedef enum { MF_CLASS_INSTRUCTION = 0, MF_CLASS_CONTEXT = 1, MF_CLASS_NORMAL = 2, MF_CLASS_MEETING = 3 } mf_class_t;   /* meeting: a capture the server commanded (docs/protocol-capture.md) */
typedef enum { MF_SEG_NEW = 0, MF_SEG_SENT = 1, MF_SEG_CONFIRMED = 2 } mf_seg_state_t;

/* mf_seg_t.flags */
#define MF_SEGF_OPEN 0x01u         /* still being written */
#define MF_SEGF_HAS_SPAN 0x02u     /* ptt_span_* is set */
#define MF_SEGF_HAS_ANCHOR 0x04u   /* wall_start_ms is set (the relay had corrected the clock) */
#define MF_SEGF_HAS_MEMO 0x08u     /* pressed and released are set */
#define MF_SEGF_DROPPED 0x10u      /* audio gone: the emergency order or the overwrite policy took it */
#define MF_SEGF_RECOVERED 0x20u    /* closed by mount after a power loss */
#define MF_SEGF_SEALED 0x40u       /* the segment is sealed (core/mf_seal.h): its first record is the header of the wrapped keys, the rest are blocks */

typedef struct {
    uint64_t clock_ms;
    uint64_t mono_ms;
} mf_stamp_t;

/* docs/voice-ask-protocol.md: how a memo or an Ask was started. All zero on every other segment, and on a segment written before the voice Ask existed.
 * Kept in the segment's entry after its checksum (bytes the older firmware never reads), so an image that is reverted can still mount the card. */
typedef enum { MF_PRESS_NONE = 0, MF_PRESS_SINGLE, MF_PRESS_DOUBLE, MF_PRESS_TRIPLE, MF_PRESS_HOLD } mf_press_t;
#define MF_PRESSES 4               /* the patterns that carry an action */
#define MF_ACTION_MAX 16           /* an action id, with its end */
#define MF_THREAD_MAX 16           /* a thread id, with its end */
#define MF_CUE_MARKS 3             /* cues played while the segment was open, at most */

typedef struct {
    uint32_t at_ms, len_ms;        /* offset from the start of the segment, and how long it sounds or buzzes */
} mf_cue_mark_t;

typedef struct {
    uint8_t press;                 /* mf_press_t */
    uint8_t nmarks;
    uint16_t turn;                 /* the turn number the `listen` command named, 0 when none */
    char action[MF_ACTION_MAX];    /* the action id the button map gave the press ("memo", "ask", ...), empty for none */
    char thread_id[MF_THREAD_MAX]; /* a turn of a conversation: the thread the `listen` command named, empty for none */
    mf_cue_mark_t marks[MF_CUE_MARKS];
} mf_seg_voice_t;

typedef struct {
    uint32_t rec;                  /* recording number; the wire id is "r<rec>" */
    uint32_t seq;
    uint8_t klass;                 /* mf_class_t */
    uint8_t state;                 /* mf_seg_state_t */
    uint8_t lane;
    uint8_t flags;
    uint32_t context_for;          /* recording number of the memo a context segment belongs to; 0 when none */
    mf_stamp_t start;
    mf_stamp_t pressed;            /* memo only */
    mf_stamp_t released;
    uint64_t wall_start_ms;
    uint32_t span_start_ms;        /* the stretch written during a memo capture, offset into the segment */
    uint32_t span_end_ms;
    uint32_t packets;
    uint32_t length_ms;
    uint32_t length_bytes;
    uint8_t sha256[32];            /* valid once closed */
    uint64_t start_abs;            /* position in the lane's log */
    uint64_t slot;                 /* absolute table slot in the lane */
    mf_seg_voice_t voice;          /* how a memo or an Ask was started */
} mf_seg_t;

typedef struct {
    mf_seg_voice_t voice;          /* written to the entry at the close */
    uint32_t packets;              /* closing figures; the hash and the length come from what was written */
    mf_stamp_t pressed, released;
    bool has_memo;
    bool has_span;
    uint32_t span_start_ms, span_end_ms;
    bool has_anchor;
    uint64_t wall_start_ms;
} mf_close_t;

typedef enum {
    MF_MOUNT_OK = 0,
    MF_MOUNT_BLANK,                /* nothing on it: format only after the owner confirms */
    MF_MOUNT_FOREIGN,              /* another filesystem, or another wearable's ring: same rule */
    MF_MOUNT_V1,                   /* an old ring; upgrade only once everything in it is synced */
    MF_MOUNT_NO_CARD,
    MF_MOUNT_IO,
} mf_mount_t;

typedef enum { MF_STORE_OK = 0, MF_STORE_NO_STORAGE, MF_STORE_FOREIGN, MF_STORE_BLANK, MF_STORE_IO_ERROR, MF_STORE_FULL } mf_store_state_t;

typedef enum { MF_ON_FULL_STOP = 0, MF_ON_FULL_OVERWRITE_CONFIRMED = 1 } mf_on_full_t;

typedef struct {
    uint8_t warn_pct;
    uint8_t full_pct;
    uint8_t on_full;               /* mf_on_full_t */
} mf_store_policy_t;

typedef enum { MF_NOTE_WARN = 1, MF_NOTE_FULL, MF_NOTE_NO_STORAGE, MF_NOTE_IO_ERROR, MF_NOTE_FOREIGN, MF_NOTE_BLANK, MF_NOTE_LOST, MF_NOTE_GAP } mf_note_kind_t;

typedef struct {
    uint8_t kind;                  /* mf_note_kind_t */
    uint8_t used_pct;
    uint32_t rec, seq;             /* MF_NOTE_LOST: the segment whose audio was overwritten before the server confirmed it */
    uint64_t from_mono_ms, to_mono_ms;   /* MF_NOTE_GAP */
} mf_note_t;

typedef struct {
    uint64_t used_bytes;           /* in the ambient lane, including audio waiting to be reclaimed */
    uint64_t total_bytes;          /* of the card */
    uint32_t unconfirmed;          /* segments in state new or sent */
    uint32_t lost;                 /* segments overwritten before confirmation */
    uint8_t used_pct;
    uint8_t state;                 /* mf_store_state_t */
    uint32_t worst_io_stall_ms;
} mf_store_stats_t;

typedef struct {
    uint64_t table_start;          /* sector */
    uint64_t data_start;           /* sector */
    uint64_t data_bytes;
    uint32_t slots;
    uint64_t head_abs, tail_abs;   /* bytes appended and reclaimed, monotonic */
    uint64_t slot_head, slot_tail;
    uint64_t flushed_abs;          /* bytes written to the card as whole sectors */
    uint8_t part[MF_SECTOR];       /* the sector being filled */
    bool open;
    mf_seg_t cur;
    uint32_t cur_ver;              /* version of the open segment's entry */
    mf_sha256_t sha;
    uint16_t counter;
    bool sealed;                   /* the open segment is being sealed: `seal` holds its keys and the block in progress */
    mf_seal_t seal;
} mf_lane_t;

typedef struct {
    uint32_t memo_bytes;           /* size of the memo lane, 0 for the default (4 MB) */
    uint32_t slot_bytes;           /* one table slot per this many data bytes, 0 for the default (1 MB; fewer than 64 slots never) */
} mf_store_cfg_t;

typedef struct {
    const mf_storage_t *hw;
    char device_id[16];
    mf_store_cfg_t cfg;
    mf_store_policy_t policy;
    bool mounted;
    uint32_t format_gen;
    uint32_t cursor_seq;
    uint64_t sectors;
    mf_lane_t lane[MF_LANES];
    mf_store_state_t state;
    uint32_t lost;
    bool warned;
    uint64_t gap_from;
    mf_note_t notes[16];
    uint8_t note_head, note_count;
    uint64_t now_ms;
    uint32_t stall_ms;
    uint64_t last_io_ms;           /* the last time the card was touched (a read, a write or a sync) */
    bool asleep;                   /* the card's supply was cut by mf_store_sleep_if_idle and nothing has touched it since */
    uint32_t sleeps, wakes;        /* how many times the card was powered down, and woken by an access */
    uint8_t mount_fails;           /* mounts in a row that failed in mf_store_poll_card */
    uint64_t mount_retry_ms;       /* the next try is not before this time */
    mf_sec_t *sec;                 /* when it holds a server key, new segments are sealed (core/mf_seal.h); NULL: never */
} mf_store_t;

#define MF_MOUNT_RETRY_MIN_MS 1000u    /* the wait after the first failed mount; it doubles with each one */
#define MF_MOUNT_RETRY_MAX_MS 60000u

void mf_store_init(mf_store_t *s, const mf_storage_t *hw, const char *device_id, const mf_store_cfg_t *cfg);
void mf_store_set_policy(mf_store_t *s, const mf_store_policy_t *p);
/* the keys new segments are sealed with. A segment already open keeps the way it began (sealed or not). */
void mf_store_set_sec(mf_store_t *s, mf_sec_t *sec);

/* The device's clock, so notes and recovered segments carry a time. Call before mount and as time passes. */
void mf_store_tick(mf_store_t *s, uint64_t mono_ms);

/* Detect and load a ring. Never writes a blank or foreign card; reports it. A power loss is repaired here (open segments are closed). */
mf_mount_t mf_store_mount(mf_store_t *s);

/* Lay down a fresh ring, destroying whatever is on the card. Only after the owner confirmed (CmdFormat). Leaves the ring mounted. */
int mf_store_format(mf_store_t *s);

/* A pulled card shows up as I/O errors or a missing card. Call periodically: it remounts when the card is back, logs the gap, and
 * reports a blank or foreign replacement. Returns the state afterwards. */
mf_store_state_t mf_store_poll_card(mf_store_t *s);

/* Cuts the card's supply when the card has been untouched for `idle_ms`, no segment is open in either lane and the storage can switch its
 * supply (hw->power). It syncs first, so the card holds everything the core claims. Any later access wakes the card (the port starts it
 * from cold) and counts a wake. Returns 1 when the card was powered down by this call, else 0. Call once in a while, not on every frame. */
int mf_store_sleep_if_idle(mf_store_t *s, uint32_t idle_ms);
bool mf_store_asleep(const mf_store_t *s);
/* Wakes a sleeping card ahead of its first access, so the start up time (the supply's rise and the card's own initialisation) is not
 * spent inside the call that opens a segment. The recorder calls it on the first voiced frame and on a button press, before the speech
 * detector has decided. Does nothing when the card is awake. Returns 0, or the port's error (the next access tries again). */
int mf_store_wake(mf_store_t *s);

/* Version 1 ring: how many segments nobody synced yet (open or not acked). */
int mf_store_v1_unsynced(mf_store_t *s);
/* Replace a version 1 ring with a version 2 ring. -EBUSY while mf_store_v1_unsynced() is above 0. */
int mf_store_upgrade_v1(mf_store_t *s);

/* Open a segment in `lane` (memos in MF_LANE_MEMO, everything else in MF_LANE_AMBIENT). `seg` carries rec, seq, klass, start,
 * context_for; the slot and position are filled in. -ENOSPC when the lane's policy or capacity refuses it. */
int mf_store_begin(mf_store_t *s, uint8_t lane, mf_seg_t *seg);
/* Append one packet (20 ms) to the lane's open segment. -ENOSPC when the lane is full; the segment stays open and valid. */
int mf_store_append(mf_store_t *s, uint8_t lane, const uint8_t *packet, uint16_t len);
/* Close the open segment: writes its hash and length, then syncs. */
int mf_store_close(mf_store_t *s, uint8_t lane, const mf_close_t *info, mf_seg_t *out);
/* Throw the open segment away (a memo capture that was a double tap or a pocket tap): its entry is marked dropped and confirmed, and the
 * space comes back with the next reclaim. Nothing about it reaches a relay. */
int mf_store_discard(mf_store_t *s, uint8_t lane);
/* Flush the partial sector, sync, and write a cursor. Call about once a second while audio flows. The cursor itself becomes durable at
 * the next sync (bytes first, claim second), so a power loss costs the open segment's audio since the second to last sync. A close syncs
 * again and loses nothing. */
int mf_store_sync(mf_store_t *s);

/* Live segments (not yet reclaimed), both lanes, oldest first by start. */
int mf_store_list(mf_store_t *s, mf_seg_t *out, int max);
/* Visit every live segment, lane by lane, each lane oldest first, without a list in RAM. `fn` returns non zero to stop. */
int mf_store_scan(mf_store_t *s, int (*fn)(const mf_seg_t *g, void *ctx), void *ctx);
int mf_store_find(mf_store_t *s, uint32_t rec, uint32_t seq, mf_seg_t *out);
/* new to sent to confirmed; never backwards. -EINVAL for a backward move, -ENOENT for an unknown segment. */
int mf_store_set_state(mf_store_t *s, uint32_t rec, uint32_t seq, mf_seg_state_t state);
/* Mark an ambient segment as context for a memo (the segments of the last context window, at the press). */
int mf_store_set_class(mf_store_t *s, uint32_t rec, uint32_t seq, mf_class_t klass, uint32_t context_for);
/* Read bytes of a closed segment. Returns bytes read, 0 at the end, or a negative errno. */
int mf_store_read(mf_store_t *s, uint32_t rec, uint32_t seq, uint32_t off, uint8_t *buf, uint32_t len);

/* The batched delete: free the space of leading confirmed segments in both lanes. Run while charging when possible. Returns bytes freed. */
int64_t mf_store_reclaim(mf_store_t *s);

void mf_store_stats(mf_store_t *s, mf_store_stats_t *out);
bool mf_store_take_note(mf_store_t *s, mf_note_t *out);

/* Checks every recorded stored byte of a segment against its hash; 0 when it matches. For tests and the relay's resend. */
int mf_store_verify(mf_store_t *s, uint32_t rec, uint32_t seq);

#endif /* MF_STORE_H */
