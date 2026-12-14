/*
 * The speech detector: permissive on the wearable, precise on the server.
 *
 * Its only job is "might be speech, start keeping audio". A false start costs a few seconds of storage; a missed start loses a sentence.
 * It takes frames of 20 ms (16 kHz, 16 bit) and keeps, per frame:
 *
 *  - the level of the speech band (about 300 Hz to 3.4 kHz) and the share of all energy that lies in it, which rejects rumble (engines,
 *    wind, a fan) however loud it is;
 *  - a running estimate of the background level. It falls within about 1 s when the place gets quieter, so soft speech in a quiet room is
 *    caught at once, and rises over about 8 s when it gets louder, so a short burst of speech is never learned as background. It does not
 *    learn while speech is present (frozen while speech is active and its envelope still moves at the syllable rate, 3 to 6 Hz), and it
 *    has a ceiling, so a long conversation in a loud place does not teach the detector to ignore speech;
 *  - the syllable rate modulation of the envelope over the last second. Steady noise has none, so it cannot hold the detector open or
 *    freeze the background estimate: walking from a quiet room into a street triggers recording for the first seconds (accepted), then
 *    steady traffic stops triggering while speech still stands out.
 *
 * Floating point (single precision): every board has an FPU. Deterministic, no allocation.
 */
#ifndef MF_VAD_H
#define MF_VAD_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_hal.h"

#define MF_VAD_FRAME_MS 20u
#define MF_VAD_FPS 50u

typedef struct {
    float z1[2][2];                     /* the two biquads (high pass, low pass), two state values each */
    float level_hist[MF_VAD_FPS];       /* band level in dB for the last second, a ring */
    uint32_t hist_n;
    uint32_t frames;
    float floor_db;
    float mod_score;
    uint32_t onset_cnt;
    uint32_t hang_left;
    bool active;
    uint32_t active_frames;
    bool last_voiced, last_rejected_band;   /* the last frame's verdict, for the diagnostics log (core/mf_diag.h) */
    uint32_t relearn_left;              /* frames left of a hint that the wearer moved: the background follows quickly (mf_vad_relearn) */
} mf_vad_t;

typedef struct {
    bool voiced;                        /* this frame stands out from the background and sits in the speech band */
    bool active;                        /* recording should be on: onset seen and the hangover has not run out */
    bool onset;                         /* active became true on this frame */
    bool rejected_band;                 /* loud enough to count but refused: too little of the energy lies in the speech band (rumble) */
    float level_db;                     /* speech band level, dB below full scale (negative) */
    float floor_db;
    float mod_score;                    /* dB of envelope movement at the syllable rate */
} mf_vad_out_t;

void mf_vad_init(mf_vad_t *v);
/* A hint that the wearer moved (core/mf_motion.h): they are probably somewhere else, so for the next few seconds the background estimate
 * follows the sound in both directions as fast as in the first second after start up. Never while speech is present (the estimate must not
 * learn a conversation as background), and the detector works the same without any hint. */
void mf_vad_relearn(mf_vad_t *v);
/* The microphone slept and will go on (core/mf_micsleep.h): the second of levels that the modulation score reads and the count towards an onset are
 * from before the sleep and no longer describe the sound, so they are cleared. What the detector learned of the background (floor_db, frames) is kept. */
void mf_vad_resume(mf_vad_t *v);
/* threshold_db: how far above the background speech must rise (recording rules, default 9). hangover_s: recording continues this long
 * after the last speech so pauses do not split a conversation (default 10). */
void mf_vad_frame(mf_vad_t *v, const int16_t pcm[MF_FRAME_SAMPLES], uint8_t threshold_db, uint8_t hangover_s, mf_vad_out_t *out);

#endif
