/*
 * The relay protocol, version 1, on the device side (the protocol models of the Texzel server are the source of truth).
 *
 * The device writes the capability record, status, segment records and notifications, and reads the policy and commands. Every message
 * it writes is the canonical text of the shared fixtures (sorted keys, no spaces), byte for byte. Every message it reads is checked
 * against the same ranges the server's schemas enforce, so an unknown command or a future protocol version is refused, not guessed at.
 */
#ifndef MF_PROTO_H
#define MF_PROTO_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_cue.h"
#include "mf_store.h"

#define MF_PROTOCOL 1
#define MF_ID_MAX 32
#define MF_FW_MAX 24
#define MF_UPD_MAX 12

typedef enum { MF_MEMO_GESTURE_TAP = 1, MF_MEMO_GESTURE_PTT = 2 } mf_gesture_t;       /* a mask in the capability, one value in the policy */
typedef enum { MF_UPLOAD_IMMEDIATE = 0, MF_UPLOAD_BURSTS, MF_UPLOAD_CHARGING, MF_UPLOAD_MANUAL } mf_upload_t;
typedef enum { MF_DETECT_ALWAYS_ON = 0, MF_DETECT_PUSH_TO_TALK, MF_DETECT_ALWAYS_RECORD } mf_detect_t;
typedef enum { MF_STORAGE_SD_CARD = 0, MF_STORAGE_SD_NAND, MF_STORAGE_FLASH } mf_storage_kind_t;
typedef enum { MF_MIC_PDM = 0, MF_MIC_T5838, MF_MIC_I2S } mf_mic_kind_t;
typedef enum { MF_RAM_SMALL = 0, MF_RAM_MEDIUM, MF_RAM_LARGE } mf_ram_tier_t;
typedef enum { MF_ADV_FAST = 0, MF_ADV_QUICK, MF_ADV_NORMAL, MF_ADV_SLOW, MF_ADV_SLEEP, MF_ADV_PRIORITY, MF_ADV_HELD } mf_adv_phase_t;

/* The buffer for one capability record. The longest one that the fields allow, with every optional entry present, is 1260 bytes (tests/test_safe.c). */
#define MF_CAP_JSON_MAX 1408

/* What a board is, as values. A board directory supplies one; nothing in core names a board. */
typedef struct {
    char device_id[MF_ID_MAX];
    const char *model;
    const char *board;
    char fw_version[MF_FW_MAX];
    /* Additive, protocol stays 1 (docs/profiles.md). The profile id (for example "omi/dk2") and the SHA-256 of the profile file that the build embedded
     * (64 hex digits, empty when the build had no file). Both empty: nothing below is reported. `clusters` carries live values only: the runtime API revision of this image
     * (0: no runtime in this build) and the free app space (0 for the same reason), and a camera that this build leaves off (only when the board has one). */
    char profile[48];
    char profile_hash[65];
    uint32_t runtime_rev;
    uint32_t free_app;
    bool camera_present;
    bool camera_on;
    char image_sha256[65];        /* the SHA-256 of the running image, 64 lower case hex digits (core/mf_update.h). Empty when the board has none, and then not reported. */
    char fw_floor[MF_FW_MAX];     /* the version floor (core/mf_floor.h): no image below it is taken by an update. Empty when none is stored, and then not reported. */
    /* How the last update ended (core/mf_floor.h): "kept" (an update ended and this image stays). There is one mode and no trial boot, so no other state is sent.
     * Empty when there is no record of an earlier start, and then not reported. The record has no `protection` and no `bootloader` field any more (one mode, on the
     * bootloader the board ships with); a server still reads old records that carry them. */
    char update[MF_UPD_MAX];
    char update_version[MF_FW_MAX];
    /* Why the chip started this time (core/mf_watchdog.h): "power", "pin", "software", "watchdog", "brownout" or "other". With "watchdog", `boot_stuck` is the mask of
     * the loops that were stuck (bit 0 the application loop, bit 1 the microphone reader, 0 when none was named) and `boot_count` the watchdog resets in a row. Empty
     * where the chip does not say (native_sim, a build with no watchdog), and then not reported. */
    char boot_cause[12];
    uint8_t boot_stuck;
    uint8_t boot_count;
    /* Safe mode (core/mf_safe.h, docs/safe-mode.md): what the recorder says about its own health, only when there is something to say. It goes out as the `health` entry of `clusters`
     * (the live values), which a server of the first protocol already accepts and does not read. `mode` is an mf_boot_mode_t (0: a full start), `faults` a mask of MF_FAULT_*,
     * `crash_reason` an mf_crash_reason_t (0: no crash since the last power up), and `crash_stage`, `crash_task` the stage of the start and the task code. The fault address is
     * left out when it is 0, `crash_run` when it is 0 and `crash_up_s` when it is not known. All 0: nothing is reported. */
    struct {
        uint8_t mode;
        uint8_t faults;
        uint8_t crash_reason;
        uint8_t crash_stage;
        uint8_t crash_task;
        uint8_t crash_run;
        uint8_t crash_total;
        uint16_t crash_up_s;
        uint32_t crash_pc;
    } health;
    struct {
        uint8_t kind;              /* mf_storage_kind_t */
        uint64_t bytes;
        bool removable, card_detect;
    } storage;
    struct {
        uint8_t kind;              /* mf_mic_kind_t */
        bool hw_wake;
    } mic;
    bool wifi, motion, battery_sensing;
    uint8_t ram_tier;              /* mf_ram_tier_t: sets the pre-roll and stall buffer sizes */
    uint8_t buttons;
    /* docs/voice-ask-protocol.md: the press patterns the firmware reads (bit n is mf_press_t n + 1: single, double, triple, hold), and what the board can do to tell
     * the owner something (MF_OUT_*). Both are reported when `presses` is not 0. */
    uint8_t presses;
    uint8_t outputs;
    struct {
        uint8_t gestures;          /* mask of mf_gesture_t */
        uint8_t max_s;
        bool haptic;
    } ptt;
} mf_capability_t;

#define MF_PRESSES_ALL 0x0Fu           /* single, double, triple and hold */
#define MF_OUT_HAPTIC 0x01u            /* a vibration motor */
#define MF_OUT_TONE 0x02u              /* a speaker that can play the cue tones */
#define MF_OUT_LED 0x04u               /* an LED the firmware drives */

#define MF_MAX_STEPS 6
#define MF_MAX_RELAYS 4

/* The buttons map: what each press pattern does. The server owns the map (Settings, Buttons) and sends it as part of the
 * recording rules; the device needs it to play the right cue, to know when a pattern is off, and to end a turn on silence. `action` is an id the server chose ("memo",
 * "ask", later a workflow); "off" means the pattern does nothing. */
#define MF_TAP_WINDOW_MS_DEFAULT 400u
#define MF_TAP_WINDOW_MS_MIN 150u
#define MF_TAP_WINDOW_MS_MAX 1000u
#define MF_SILENCE_END_MS_MIN 1000u
#define MF_SILENCE_END_MS_MAX 30000u

typedef struct {
    char action[MF_ACTION_MAX];    /* "off" or an action id; never empty */
    uint8_t cue;                   /* the cue that starts it (mf_cue_t: MF_CUE_NONE, MF_CUE_MEMO_START or MF_CUE_ASK_START) */
    bool listen_after_reply;       /* for the relay: it sends `listen` after a spoken reply. The device does not act on it. */
    uint16_t silence_end_ms;       /* 0: the turn ends only on a press; else it also ends after this much silence (1000 to 30000), and a 300 ms confirm */
} mf_button_t;

typedef struct {
    bool present;                  /* the policy carried a `buttons` block. With none, mf_buttons_default is in force and the policy's text has no block. */
    uint16_t tap_window_ms;        /* after the last release, a press that does not come within this ends the count (250, 400 or 600 in Settings) */
    mf_button_t press[MF_PRESSES]; /* index mf_press_t - 1 */
} mf_buttons_t;

/* Press = Memo, Double = Ask, Triple and Hold = off (plan D2). Ask ends on 1.5 s of silence, Memo only on a press. */
void mf_buttons_default(mf_buttons_t *b);
bool mf_button_is_off(const mf_button_t *b);
#define MF_BYTES_PER_HOUR 15000000u   /* about 15 MB an hour of Opus at 32 kbit/s, what the Devices page divides by */

typedef struct {
    uint16_t until_s;
    uint16_t interval_ms;
} mf_adv_step_t;

typedef struct {
    uint32_t version;
    struct {
        uint8_t mode;              /* mf_upload_t */
        uint16_t burst_minutes;
    } upload;
    struct {
        mf_adv_step_t steps[MF_MAX_STEPS];
        uint8_t nsteps;
        uint16_t sleep_on_s, sleep_interval_ms, sleep_off_s;
        uint16_t fast_reset_s;
    } adv;
    struct {
        uint8_t mode;              /* mf_detect_t */
        uint8_t threshold_db, hangover_s, preroll_s;
    } detector;
    mf_store_policy_t storage;
    struct {
        uint8_t gesture;           /* one mf_gesture_t */
        uint8_t max_s;
        uint16_t context_window_s;
        uint8_t discard_without_speech_s;
        mf_adv_step_t priority[MF_MAX_STEPS];
        uint8_t npriority;
    } ptt;
    mf_buttons_t buttons;          /* what each press pattern does (present: false when the rules carry no block) */
} mf_policy_t;

/* The map in force for a policy: its own block, or the default when it has none (a recorder whose server does not know buttons yet still gets Press = Memo, Double = Ask). */
const mf_buttons_t *mf_buttons_of(const mf_policy_t *p);

/* The defaults of texzel_server.protocol.default_policy (while recording rules are NEXT). */
void mf_policy_default(mf_policy_t *p, uint32_t version);

/* ---- commands the device reads */
typedef enum {
    MF_CMD_NONE = 0, MF_CMD_CONFIRM, MF_CMD_MARK_SENT, MF_CMD_ACK_PRIORITY, MF_CMD_SET_POLICY, MF_CMD_SET_ORDER, MF_CMD_HANDOVER,
    MF_CMD_RELEASE, MF_CMD_SET_TIME, MF_CMD_FORMAT_CARD, MF_CMD_READ_SEGMENT, MF_CMD_OFFER,
    MF_CMD_POWER_OFF,              /* {"cmd":"power_off","confirmed":true}, answered by {"cmd":"power_off","note":"ack"} before the device powers off */
    MF_CMD_CAPTURE,                /* {"cmd":"capture","on":true,"recording_id":"r9","max_s":3600} or {"cmd":"capture","on":false}; docs/protocol-capture.md */
    MF_CMD_UNPAIR,                 /* {"cmd":"unpair","confirmed":true}: forget every bond and the phone's key (docs/sec10-protocol.md) */
    MF_CMD_FORGET_PHONE,           /* {"cmd":"forget_phone"}: forget the phone's key and every bond, so the phone can no longer open audio or connect */
    MF_CMD_SET_VIEWER,             /* {"cmd":"set_viewer","pub":"<base64url of the phone's P-256 point>"}: the key audio is also sealed to */
    MF_CMD_UPDATE_MODE,            /* {"cmd":"update_mode","target":"ble","confirmed":true,"sha256":"<64 hex>","min_version":"x.y.z"}: open the update door for the image with that hash (core/mf_update.h, docs/ota-ble.md) */
    MF_CMD_CUE,                    /* {"cmd":"cue","kind":"done"|"error"|"processing"|"conversation_over"}: play a cue (core/mf_cue.h, docs/voice-ask-protocol.md) */
    MF_CMD_LISTEN,                 /* {"cmd":"listen","thread_id":"t1","wait_s":8}: open the microphone for the reply wait of a conversation */
} mf_cmd_kind_t;

/* The wire name of a command ("capture"), or "" for a kind that has none. */
const char *mf_cmd_name(uint8_t kind);

/* ---- the capture command: a commanded capture of the microphone, recorded as class meeting */
#define MF_CAPTURE_CHANNELS 1          /* what the capability record lists as the mic input */
#define MF_CAPTURE_RATE 16000
#define MF_CAPTURE_MAX_S 86400u        /* the schema bound: RecordingRules.priority_max_min is at most 1440 minutes. The relay clamps to the rule; this is the device's own limit */
#define MF_CAPTURE_MIN_BATT_PCT 10     /* off the charger, a capture is refused at or below this and stops by itself when the cell falls to it */

typedef enum { MF_CAPTURE_STARTED = 0, MF_CAPTURE_STOPPED, MF_CAPTURE_REFUSED } mf_capture_state_t;
/* why a capture was refused or ended; the wire names are in mf_proto.c */
typedef enum {
    MF_CAPTURE_R_NONE = 0, MF_CAPTURE_R_OWNER, MF_CAPTURE_R_MAX_LENGTH, MF_CAPTURE_R_BUTTON, MF_CAPTURE_R_LOW_BATTERY, MF_CAPTURE_R_STORAGE_FULL,
    MF_CAPTURE_R_STORAGE_ERROR, MF_CAPTURE_R_NO_STORAGE, MF_CAPTURE_R_POWER_OFF, MF_CAPTURE_R_BUSY, MF_CAPTURE_R_RECORDING_ID_IN_USE,
} mf_capture_reason_t;

typedef struct {
    uint8_t state;                 /* mf_capture_state_t */
    uint8_t reason;                /* mf_capture_reason_t; MF_CAPTURE_R_NONE on a start */
    bool by_command;               /* the answer to a command, else the device ended it by itself */
    uint32_t rec;                  /* 0 when no capture was running */
    uint32_t elapsed_s;
    uint32_t max_s;
} mf_capture_note_t;

/* Why a relay asks what a recorder offers (protocol.models.OfferReason). The values are the pull reasons of core/mf_dev.h. */
#define MF_OFFER_PAGE 2        /* entries in one offer note: a note is at most 1024 bytes and an entry is about 330 */

#define MF_CMD_MAX_REFS 4
#define MF_CMD_MAX_SEQS 64
#define MF_RELAY_ID 24

typedef struct {
    uint32_t rec;
    uint8_t nseq;
    uint32_t seqs[MF_CMD_MAX_SEQS];
} mf_segref_t;

typedef struct {
    uint8_t kind;                  /* mf_cmd_kind_t */
    uint8_t nrefs;
    mf_segref_t refs[MF_CMD_MAX_REFS];             /* confirm, mark_sent */
    uint8_t nrecs;
    uint32_t recs[MF_CMD_MAX_REFS * 4];            /* ack_priority */
    mf_policy_t policy;                            /* set_policy */
    char relays[MF_MAX_RELAYS][MF_RELAY_ID];       /* set_order; handover uses relays[0] */
    uint8_t nrelays;
    uint32_t order_version;
    uint64_t wall_ms;                              /* set_time */
    struct {                                       /* read_segment (core/mf_xfer.h) */
        uint32_t rec, seq, offset, length;
        uint16_t chunk, tag;
    } read;
    struct {                                       /* offer: reason is an mf_pull_t (core/mf_dev.h) */
        uint8_t reason;
        uint32_t start;
        uint16_t tag;
    } offer;
    struct {                                       /* capture */
        bool on;
        uint32_t rec, max_s;                       /* only when on */
    } capture;
    uint8_t viewer_pub[65];                        /* set_viewer: an uncompressed P-256 point */
    uint8_t update_target;                         /* update_mode: an mf_update_target_t (core/mf_update.h) */
    struct {                                       /* update_mode: the in app update gate (docs/ota-ble.md) */
        bool has_sha;                              /* "sha256" was 64 hex digits */
        uint8_t sha[32];                           /* the hash of the image that the server approved */
        char min_version[24];                      /* "min_version", a version floor to keep, or empty */
    } update;
    uint8_t cue;                                   /* cue: an mf_cue_t the relay may ask for (mf_cue_relay_may_ask) */
    struct {                                       /* listen */
        char thread_id[MF_THREAD_MAX];
        char action[MF_ACTION_MAX];                /* the action id the turn is stamped with; "ask" when the command names none */
        uint8_t wait_s;                            /* 1 to 30: how long to wait for the owner to start speaking */
        uint16_t turn;                             /* 0 when the command names none */
    } listen;
} mf_cmd_t;

/* ---- the listen command: the answer and the later notes. {"cmd":"listen","note":"started"|"refused"|"timeout"|"stopped","thread_id":"t1"} with "reason" when refused or
 * stopped. `started` or `refused` answers the command. `timeout` (nobody spoke within wait_s) and `stopped` (the owner pressed the button) come later, on their own. A turn the owner
 * did speak is not a note: it is a segment, with the thread_id in its record. */
typedef enum { MF_LISTEN_STARTED = 0, MF_LISTEN_REFUSED, MF_LISTEN_TIMEOUT, MF_LISTEN_STOPPED } mf_listen_state_t;
typedef enum {
    MF_LISTEN_R_NONE = 0, MF_LISTEN_R_BUSY, MF_LISTEN_R_LOW_BATTERY, MF_LISTEN_R_STORAGE_FULL, MF_LISTEN_R_STORAGE_ERROR, MF_LISTEN_R_NO_STORAGE, MF_LISTEN_R_POWER_OFF, MF_LISTEN_R_BUTTON,
} mf_listen_reason_t;

typedef struct {
    uint8_t state;                 /* mf_listen_state_t */
    uint8_t reason;                /* mf_listen_reason_t */
    char thread_id[MF_THREAD_MAX];
} mf_listen_note_t;

/* Parse a recording id of the form r<number>. */
bool mf_rec_parse(const char *id, uint32_t *rec);

/* ---- reading: 0, or a negative errno (-EINVAL for anything the schema refuses, -ENOSYS for a command this firmware does not know) */
int mf_policy_parse(const char *json, int len, mf_policy_t *out);
int mf_cmd_parse(const char *json, int len, mf_cmd_t *out);

/* ---- writing: the length of the text, or -1 if it did not fit */
int mf_capability_json(const mf_capability_t *c, char *buf, int cap);
int mf_policy_json(const mf_policy_t *p, char *buf, int cap);
int mf_segment_json(const char *device_id, const mf_seg_t *g, char *buf, int cap);

typedef struct {
    mf_stamp_t at;
    uint8_t battery_pct;
    bool charging;
    mf_store_stats_t storage;
    uint32_t pending_instruction, pending_context;
    bool has_oldest;
    mf_stamp_t oldest_instruction_at;
    uint8_t adv_phase;             /* mf_adv_phase_t */
    bool recording;
    uint32_t policy_version;
    bool capture;                  /* a commanded capture is running: the status then carries a "capture" object */
    uint32_t capture_rec, capture_elapsed_s, capture_max_s;
} mf_status_t;

int mf_status_json(const char *device_id, const mf_status_t *s, char *buf, int cap);

typedef enum { MF_NOTE_J_PRIORITY_READY = 1, MF_NOTE_J_STORAGE, MF_NOTE_J_LOST, MF_NOTE_J_GAP } mf_note_j_t;

/* Notifications: priority_ready is the device's own; the rest come from the storage core's notes. */
int mf_note_priority_ready_json(uint32_t rec, const uint32_t *segs, int nsegs, char *buf, int cap);
/* Audio overwritten before the server confirmed it: the owner is told exactly which segments. */
int mf_note_lost_json(uint32_t rec, const uint32_t *seqs, int n, char *buf, int cap);
/* The answer to read_segment: what the frames that follow carry (`status` is an mf_read_status_t; no frame follows unless it is 0). */
int mf_note_segment_read_json(uint32_t rec, uint32_t seq, uint16_t tag, uint32_t size, uint32_t offset, uint32_t length, int status, char *buf, int cap);
/* The answer to mark_sent and confirm: the segments the command named, now in that state (or already past it, or gone). */
int mf_note_ack_json(int cmd_kind, const mf_segref_t *refs, int nrefs, char *buf, int cap);
/* The answer to power_off: {"cmd":"power_off","note":"ack"}. It is sent before the device powers off, never after. */
int mf_note_power_off_ack_json(char *buf, int cap);
/* The answer to unpair, forget_phone and set_viewer: {"cmd":"<name>","note":"ack"}, sent once the change is saved. */
int mf_note_cmd_ack_json(uint8_t cmd_kind, char *buf, int cap);
/* The answer to update_mode: {"cmd":"update_mode","note":"ack","target":"usb"}, sent before the recorder restarts or opens the door, or
 * {"cmd":"update_mode","note":"refused","reason":"recording"|"battery"|"no_usb"|"unsupported","target":"usb"} when it will not. `target` is an mf_update_target_t. */
int mf_note_update_json(uint8_t target, const char *refused_reason, char *buf, int cap);
/* A command the recorder refused for want of a good signature: {"cmd":"<name>","note":"unsigned","reason":"<why>"}. The microphone did not start, nothing was
 * deleted. `name` is the command's wire name, or "signed" when the envelope itself was refused before the command could be read. */
int mf_note_unsigned_json(const char *name, const char *reason, char *buf, int cap);
/* The capture note: the answer to a capture command (by_command) or the device ending a capture by itself. -1 if it did not fit. */
int mf_note_capture_json(const mf_capture_note_t *n, char *buf, int cap);
/* The notes of the listen command, see mf_listen_note_t. -1 if it did not fit. */
int mf_note_listen_json(const mf_listen_note_t *n, char *buf, int cap);
/* The answer to cue: {"cmd":"cue","kind":"done","note":"ack"}. */
int mf_note_cue_json(uint8_t cue, char *buf, int cap);
/* The answer to offer: a page of at most MF_OFFER_PAGE entries from index `start` of `total`, each with its size in bytes (length_bytes). */
int mf_note_offer_json(uint16_t tag, uint32_t start, uint32_t total, const mf_seg_t *page, int npage, char *buf, int cap);
/* Returns -1 when the note has no wire form (a plain I/O error is shown through the status), else the length. `now` supplies the clock
 * offset to turn monotonic times into stamps. */
int mf_note_json(const mf_note_t *n, int64_t clock_offset_ms, char *buf, int cap);

#endif
