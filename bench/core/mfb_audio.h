/*
 * Audio measurements of the benchmark: the level of a frame, its 1 kHz component (the reference tone played from a phone) and a
 * repeatable test signal for timing the encoder. Plain C, host tested. Nothing here keeps samples: a frame is reduced to a few numbers.
 */
#ifndef MFB_AUDIO_H
#define MFB_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_hal.h"

#define MFB_TONE_HZ 1000u

typedef struct {
    float rms;            /* in 16 bit steps */
    float mean;           /* the DC offset */
    int32_t peak;         /* largest absolute sample */
    float tone_rms;       /* the 1 kHz component alone, in 16 bit steps */
    float tone_frac;      /* its share of the frame's power, 0 to 1 */
} mfb_frame_t;

void mfb_analyze(const int16_t pcm[MF_FRAME_SAMPLES], mfb_frame_t *f);

/* 20 log10(level / 32768) in thousandths of a dB, never below -120000. */
int32_t mfb_dbfs_milli(float level);

/* The reference tone is heard in this frame: mostly one 1 kHz component, well above the room. noise_rms is the quiet phase's level. */
bool mfb_tone_present(const mfb_frame_t *f, float noise_rms);

/* A repeatable signal that is speech like to an encoder (a voiced buzz with formants, a 4 Hz syllable rhythm, some noise): frame number
 * n of 16 kHz audio. The same n gives the same frame on every board, so encode times compare. */
void mfb_synth_frame(uint32_t n, int16_t pcm[MF_FRAME_SAMPLES]);

#endif
