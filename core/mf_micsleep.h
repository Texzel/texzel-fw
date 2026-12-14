/*
 * When the microphone may sleep, and when it wakes (the T5838's acoustic activity detect, "AAD A").
 *
 * In AAD A the microphone draws about 20 uA with its clock stopped, against 310 to 340 uA when it runs in high quality mode (TDK DS-000383 v1.2, tables 2 and 5), and
 * raises a WAKE pin when the sound passes a threshold that the host sets in 2.5 dB steps from 60 to 97.5 dB SPL. Nothing is recorded while it
 * sleeps. This module is only the decision. The port does the hardware (ports/zephyr/mf_audio_dmic.c) and the application joins the two
 * (app/src/mf_app.c). Plain C, no platform header, time comes in as an argument.
 *
 * What it does better than a fixed loudness rule (Omi sleeps after 10 s below a fixed level):
 *  - It sleeps only after `hold_ms` with no voiced frame and no recording, and only when the background that the speech detector has learned
 *    (floor_db) is quiet enough for the hardware to tell speech from it. The threshold it programs follows that background: just above it, never
 *    below the hardware's 60 dB, never above `max_spl_db` (above that, speech no longer crosses it).
 *  - It backs off. A wake that held no speech doubles the time before the next sleep and raises the threshold one step (up to bias_max), so a
 *    steady place with bangs and traffic does not flap. A wake with speech, or any speech while the microphone listens, resets both.
 *  - It never sleeps while the recorder is busy (a recording, a memo, an Ask, a commanded capture, always_record, push to talk), or while the
 *    button is down. A busy recorder, a press and a safety timer wake it at once. A press is remembered (mf_ms_button) so a tap that is over
 *    before the first frame is not lost.
 *  - It fails safe. If the sleep cannot be set up, or the wake cannot restart the microphone, sleep is switched off for good and the reason is
 *    kept (mf_ms_why_name). A microphone that wakes again and
 *    again at once (a stuck WAKE pin: one owner measured two pendants that did exactly that) is given up after `stuck_n` tries: sleep is off until the next start.
 *
 * Calls, in one pass of the application loop: mf_ms_frame for each frame the microphone gave, then mf_ms_step once. When step returns
 * MF_MS_ACT_SLEEP the caller stops the microphone and arms the hardware at mf_ms_level(), then reports mf_ms_entered. When it returns
 * MF_MS_ACT_WAKE the caller restarts the microphone and reports mf_ms_woke. Both are synchronous.
 */
#ifndef MF_MICSLEEP_H
#define MF_MICSLEEP_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MF_MS_LISTEN = 0,           /* the microphone runs */
    MF_MS_ENTERING,             /* step said sleep, the caller is arming the hardware */
    MF_MS_ASLEEP,
    MF_MS_WAKING                /* step said wake, the caller is restarting the microphone */
} mf_ms_state_t;

typedef enum {
    MF_MS_ACT_NONE = 0,
    MF_MS_ACT_SLEEP,
    MF_MS_ACT_WAKE
} mf_ms_act_t;

/* Why sleep is off (the diagnostics say it). MF_MS_WHY_NONE: it is on. */
typedef enum {
    MF_MS_WHY_NONE = 0,
    MF_MS_WHY_SETUP_FAILED,     /* the hardware could not be put to sleep */
    MF_MS_WHY_WAKE_FAILED,      /* the microphone did not restart after a wake, three times */
    MF_MS_WHY_WAKE_STUCK,       /* the WAKE pin was high at once, stuck_n times in a row */
    MF_MS_WHY_COUNT
} mf_ms_why_t;

typedef enum {
    MF_MS_WAKE_NONE = 0,
    MF_MS_WAKE_SOUND,           /* the WAKE pin */
    MF_MS_WAKE_BUTTON,
    MF_MS_WAKE_BUSY,            /* the recorder needs the microphone (a command, a mode change) */
    MF_MS_WAKE_SAFETY,          /* the timer */
    MF_MS_WAKE_IMMEDIATE        /* the pin was high as the hardware armed: sound during the entry, or a stuck pin */
} mf_ms_wake_t;

typedef struct {
    uint32_t hold_ms;                   /* quiet time before a sleep (15 s) */
    uint32_t hold_max_ms;               /* the backed off hold never grows past this (10 min) */
    uint32_t safety_ms;                 /* a sleep never lasts longer than this: the background is looked at again (10 min) */
    uint32_t learn_frames;              /* frames the detector must have heard before the background is trusted (500, 10 s) */
    uint32_t immediate_ms;              /* a wake sooner than this after the hardware armed is "immediate" (1 s) */
    uint32_t retry_ms;                  /* between two tries to restart the microphone (500 ms; 2 s after the third) */
    uint8_t stuck_n;                    /* immediate wakes in a row after which sleep is given up for good (3) */
    uint8_t bias_max;                   /* steps of 2.5 dB that empty wakes may raise the threshold by (4) */
    int16_t margin_db10;                /* threshold above the background, in tenths of a dB SPL (120) */
    int16_t max_spl_db10;               /* the highest threshold worth sleeping at (750) */
    int16_t spl_offset_db10;            /* dB SPL of a detector level of 0 dB: 138.0 from the datasheet, see docs (1380) */
} mf_ms_cfg_t;

typedef struct {
    uint32_t sleeps;                    /* times the hardware was armed */
    uint32_t wakes_speech;              /* sound wakes after which the detector heard speech */
    uint32_t wakes_empty;               /* sound wakes after which it did not */
    uint32_t wakes_other;               /* button, busy, safety */
    uint32_t immediate;                 /* wakes found as the hardware armed */
    uint32_t stuck;                     /* 1 when sleep was given up because the pin was stuck */
    uint32_t wake_fail;                 /* restarts that failed */
    uint64_t asleep_ms;                 /* time asleep, closed sleeps only */
} mf_ms_stats_t;

typedef struct {
    mf_ms_cfg_t cfg;
    mf_ms_state_t state;
    mf_ms_why_t why;
    bool floor_ok;                      /* the detector has learned the background */
    float floor_db;
    uint64_t last_sound_ms;             /* the last voiced frame, busy time, button time, or the end of the last wake */
    uint32_t hold_ms;                   /* the backed off hold now */
    uint8_t bias;                       /* steps added to the threshold by empty wakes */
    uint8_t level;                      /* the threshold code that step asked for */
    uint64_t asleep_since_ms, awake_since_ms, retry_at_ms;
    uint8_t immediate_streak, wake_tries;
    mf_ms_wake_t wake_kind;             /* why the last wake came */
    bool win_speech;                    /* speech was heard since the last wake */
    uint32_t last_sleep_ms;             /* how long the last sleep lasted */
    bool win_voiced;                   /* a voiced frame was heard since the last wake (speech or not) */
    bool pending_class;                /* a sound wake whose window has not been counted yet (speech or none) */
    bool slept;                         /* the hardware is armed: asleep_since_ms is valid */
    bool press_latched;
    mf_ms_stats_t stats;
} mf_ms_t;

/* The defaults above, filled in. */
void mf_ms_cfg_default(mf_ms_cfg_t *c);
void mf_ms_init(mf_ms_t *m, const mf_ms_cfg_t *cfg, uint64_t now_ms);

/* The threshold code (0 to 15, 60 dB SPL plus 2.5 dB a step) for a background of floor_db (the detector's speech band level, dB below full
 * scale) and a bias in steps. Returns -1 when the threshold would pass max_spl_db: the place is too loud to sleep in. */
int mf_ms_level_for(const mf_ms_cfg_t *c, float floor_db, uint8_t bias);
/* The dB SPL of a code, in tenths: 600 + 25 * code. */
int mf_ms_level_spl_db10(uint8_t code);

/* One frame the microphone gave: what the detector said of it (mf_vad_out_t) and how many frames it has heard. Only while LISTEN counts. */
void mf_ms_frame(mf_ms_t *m, bool voiced, bool active, float floor_db, uint32_t frames_heard, uint64_t now_ms);

typedef struct {
    bool busy;                          /* the recorder needs the microphone now (mf_rec_busy) */
    bool button;                        /* the button is down */
    bool wake_pin;                      /* the port saw a WAKE edge, or the pin is high */
} mf_ms_in_t;

mf_ms_act_t mf_ms_step(mf_ms_t *m, const mf_ms_in_t *in, uint64_t now_ms);

/* The hardware is armed (ok) or could not be (the port left the microphone running, or tried to). `wake_seen`: the pin was high or fell
 * on as the hardware armed. */
void mf_ms_entered(mf_ms_t *m, bool ok, bool wake_seen, uint64_t now_ms);
/* The microphone restarted (ok) or not. */
void mf_ms_woke(mf_ms_t *m, bool ok, uint64_t now_ms);

/* The button the recorder is shown for this frame: down now, or a press that woke the microphone and ended before the first frame came. Once. */
bool mf_ms_button(mf_ms_t *m, bool down);

bool mf_ms_asleep(const mf_ms_t *m);
mf_ms_why_t mf_ms_off_because(const mf_ms_t *m);
const char *mf_ms_why_name(mf_ms_why_t why);
/* Time asleep so far, the open sleep included. */
uint64_t mf_ms_asleep_ms(const mf_ms_t *m, uint64_t now_ms);
/* Milliseconds until step has something to do on its own (the safety wake, the end of the hold, a retry); UINT32_MAX when nothing. */
uint32_t mf_ms_next_ms(const mf_ms_t *m, uint64_t now_ms);

#endif
