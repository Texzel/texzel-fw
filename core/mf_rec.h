/*
 * The recorder: speech detection, the pre-roll and the memo gesture, driven one 20 ms frame at a time.
 *
 *  Ambient recording (always on, class normal), by the policy's mode:
 *    always_on       the detector decides. On speech the pre-roll is written first, then the live packets; recording stops when the
 *                    hangover after the last speech has run out. A new segment every `segment_s` while it lasts.
 *    always_record   no detection (meetings): one segment after another.
 *    push_to_talk    recording runs exactly while the button is held, with no pre-roll and no hangover.
 *
 *  The memo gesture (priority plan 1.3, 2.1), unless the mode is push_to_talk:
 *    tap_tap   the first press starts a capture straight into the memo lane, so the 400 ms tap window costs no speech. A second press
 *              inside the window is a double tap (Record Start): the capture is dropped and the press belongs to the button map. A
 *              second press after it ends the memo. Single pulse at the start, double pulse at the stop, long pulse for a discard.
 *    ptt       push to talk: the capture runs while the button is held (MF_MEMO_GESTURE_PTT). Tap to talk is the default.
 *    A capture with no speech in its first `discard_without_speech_s` is discarded with the long pulse; one that is never stopped ends at
 *    `max_s` and is still kept. A memo has no pre-roll. The ambient recorder keeps running underneath: at the press it seals its segment
 *    (so the last words before the press sit in a finished, hashable segment), the ambient segment written during the capture carries a
 *    ptt span the server cuts, and when the memo is kept the segments of the last `context_window_s` are marked context for it.
 *
 *  The commanded capture (docs/protocol-capture.md): {"cmd":"capture","on":true,"recording_id":"r9","max_s":3600}. It is the ambient path
 *    forced on (no detector, no pre-roll), written as one recording whose number the server chose, in segments of `segment_s`, class meeting,
 *    with the normal anchors. It is the one recording of the device that is not the detector's, so the memo lane stays free: a memo gesture
 *    during it still makes a memo (the segment in progress is sealed at the press, as for any memo; context marking leaves meeting segments
 *    alone). It ends by itself at max_s, when the cell falls to MF_CAPTURE_MIN_BATT_PCT off the charger, when the card is full or fails (the
 *    store's own full policy decides what "full" is), on a long press of the button (MF_LONG_PRESS_MS, tap_tap gesture only: with the hold
 *    gesture the button is the memo's), at power off (mf_rec_stop closes the segment cleanly), and on {"cmd":"capture","on":false}. A lost
 *    relay changes nothing: it records to the card and the segments are offered at the next connection like any others.
 *
 * Time comes in as an argument and nothing here touches hardware, so the host tests run it on recorded audio with a fake clock.
 */
#ifndef MF_REC_H
#define MF_REC_H

#include "mf_dev.h"
#include "mf_preroll.h"
#include "mf_vad.h"

typedef int (*mf_encode_fn)(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap);   /* Opus on a board; returns the packet length */

#define MF_EV_AMBIENT_STARTED 0x01u
#define MF_EV_AMBIENT_STOPPED 0x02u
#define MF_EV_MEMO_STARTED 0x04u
#define MF_EV_MEMO_KEPT 0x08u
#define MF_EV_MEMO_DISCARDED 0x10u
#define MF_EV_DOUBLE_TAP 0x20u            /* a double tap was seen: the button map's Record Start is not this module's */
#define MF_EV_CAPTURE_STOPPED 0x40u       /* a commanded capture ended by itself (its note is waiting for the relay) */

#define MF_EV_LISTEN_ENDED 0x80u          /* a listen ended with no turn (timeout, or the owner pressed): its note is waiting for the relay */
#define MF_EV_ACTION_STARTED 0x100u       /* a press pattern was resolved to an action (a memo, an Ask): the advertisement says a capture is running */

#define MF_LONG_PRESS_MS 3000u            /* a button held this long stops a commanded capture */
#define MF_HOLD_MS 600u                   /* the first press held this long is a Hold (when the buttons map has one) */
#define MF_SILENCE_CONFIRM_MS 300u        /* after the wait, this much more silence before a turn ends */
#define MF_SILENCE_MIN_SPEECH_FRAMES 25u  /* 0.5 s of speech before silence can end a turn */

typedef struct {
    mf_dev_t *dev;
    const mf_indicators_t *ind;           /* LED and haptic; may be NULL */
    mf_encode_fn encode;
    void *encode_ctx;
    uint8_t *preroll_buf;
    size_t preroll_cap;
    uint32_t segment_s;                   /* ambient rotation, 600 */
    uint16_t tap_window_ms;               /* 400 */
} mf_rec_cfg_t;

typedef struct {
    mf_rec_cfg_t cfg;
    mf_vad_t vad;
    mf_preroll_t pre;
    uint32_t frame;
    bool prev_down;
    uint32_t next_rec;
    /* the ambient segment */
    bool amb_open;
    bool amb_rec_ready;
    uint32_t amb_rec, amb_seq, amb_first_frame, amb_last_frame, amb_packets;
    mf_stamp_t amb_start;
    /* the memo capture */
    bool cap_active;
    uint32_t cap_rec, cap_press_frame, cap_voiced;
    uint64_t cap_press_ms;
    bool cap_speech;
    mf_stamp_t cap_press;
    bool span_pending;                    /* a finished capture whose span the open ambient segment still has to carry */
    uint32_t span_pf, span_rf;
    /* multi tap bookkeeping */
    bool mt_active;
    uint64_t mt_last_ms;
    uint64_t last_sync_ms;
    /* the commanded capture */
    bool meet_active;
    uint32_t meet_rec, meet_max_s;
    uint64_t meet_start_ms;
    bool saved_ready;                     /* the ambient recording's numbers, put back when the capture ends */
    uint32_t saved_rec, saved_seq;
    int amb_err;                          /* why the last ambient segment could not be opened or written to (0 when it could) */
    uint64_t down_since_ms;
    bool long_fired;
    /* the press pattern of the capture in progress (docs/voice-ask-protocol.md) */
    bool pat_open;                        /* the pattern is still being counted: the capture runs, no cue has played */
    uint8_t pat_n;                        /* presses counted */
    uint64_t pat_down_ms, pat_up_ms;      /* the last press and the last release of the count */
    bool cap_resolved;                    /* the pattern is known and its action is not off: press, action, cue and silence_end are set */
    uint8_t cap_kind;                     /* mf_press_t, 0 for a capture with no pattern (the hold gesture, a listen turn) */
    char cap_action[MF_ACTION_MAX];
    uint8_t cap_cue;                      /* the cue that started it (mf_cue_t) */
    uint16_t cap_silence_ms;              /* 0: only a press ends it */
    uint32_t cap_quiet;                   /* frames in a row with no speech */
    mf_cue_mark_t cap_marks[MF_CUE_MARKS];
    uint8_t cap_nmarks;
    bool cap_listen;                      /* the capture was opened by the listen command, not by a press */
    char cap_thread[MF_THREAD_MAX];
    uint16_t cap_turn;
    uint64_t listen_until_ms;             /* the owner must start speaking by then */
} mf_rec_t;

void mf_rec_init(mf_rec_t *r, const mf_rec_cfg_t *cfg);

/* One frame of 20 ms. `now_ms` is the monotonic time of this frame. Returns MF_EV_* bits. */
uint32_t mf_rec_frame(mf_rec_t *r, const int16_t pcm[MF_FRAME_SAMPLES], bool button_down, uint64_t now_ms);

/* the 5 s pairing hold (core/mf_pair.h) has fired. The first press of that hold started a memo capture like any press; drop it, with no
 * pulse (the pairing has its own), so the hold leaves no memo behind. Returns MF_EV_* bits (MF_EV_MEMO_DISCARDED when a capture was dropped). */
uint32_t mf_rec_drop_capture(mf_rec_t *r, uint64_t now_ms);

/* The microphone may not sleep while this is true (core/mf_micsleep.h): a segment or a memo is open, a commanded capture runs, the detector is
 * in speech or its hangover, a finished memo's span is not written yet, or the mode is not the detector's (always_record, push to talk). */
bool mf_rec_busy(const mf_rec_t *r);
/* The microphone went to sleep: the pre-roll is emptied (it ends before the sleep) and the detector forgets its last second but keeps its background. */
void mf_rec_mic_slept(mf_rec_t *r);

/* Close whatever is open (shutdown, low battery, the charger cable). A commanded capture ends with reason power_off. */
void mf_rec_stop(mf_rec_t *r, uint64_t now_ms);

/* Obey a capture command (c->kind is MF_CMD_CAPTURE) between two frames and write the answer, a capture note with by "command": started, stopped, or
 * refused with its reason. A start that repeats the running recording id is answered "started" again and changes nothing; a stop with none running is
 * answered "stopped". Returns the length of the note, or -1 if it did not fit. */
int mf_rec_capture(mf_rec_t *r, const mf_cmd_t *c, uint64_t now_ms, char *buf, int cap);

/* obey a listen command (c->kind is MF_CMD_LISTEN) between two frames: open the microphone into the memo lane for one turn of a conversation, with no cue, and write
 * the answer, a listen note "started", or "refused" with its reason. The turn ends like an Ask (on silence, or a press) and is stamped with the thread id and the action.
 * If nobody speaks within wait_s the capture is dropped with no cue and a "timeout" note waits for the relay; a press before anyone spoke drops it with a "stopped" note. */
int mf_rec_listen(mf_rec_t *r, const mf_cmd_t *c, uint64_t now_ms, char *buf, int cap);

/* play a cue (core/mf_cue.h) on this board's indicators: the cue hook when the port has one, else the nearest pulse. */
void mf_rec_cue(mf_rec_t *r, mf_cue_t kind);

#endif
