/*
 * Audio for the speech detector tests: a recorded voice over generated background.
 *
 * The voice is a real recording (tests/fixtures/audio/jfk_16k.raw: 11 s, 16 kHz, mono, 16 bit, the 1961 inaugural address, public
 * domain; its own recording noise comes with it). The background is generated: a quiet room, street traffic (low pass noise with slow
 * swells) and a car (engine harmonics under road noise). There are no recordings of a street, a car or a quiet room yet, so the noise
 * levels here are stand ins: the detector's defaults are checked on the host and calibrated on hardware.
 *
 * A scene is a list of stretches; each has a background kind and level and, optionally, the voice at a level of its own. The voice
 * loops with half a second between runs. Frames are 20 ms.
 */
#ifndef AUDIOGEN_H
#define AUDIOGEN_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_hal.h"

typedef enum { AG_QUIET = 0, AG_STREET, AG_CAR } ag_kind_t;

typedef struct {
    ag_kind_t kind;
    double seconds;
    double noise_dbfs;              /* RMS of the background */
    double speech_dbfs;             /* RMS of the voice; 0 for none */
} ag_seg_t;

#define AG_MAX_SEGS 8
#define AG_JFK_ONSET_FRAME 16u      /* the first word starts 320 ms into the clip (energy rises from -43 to -29 dBFS) */
#define AG_JFK_FRAMES 550u

typedef struct {
    ag_seg_t segs[AG_MAX_SEGS];
    int n, cur;
    uint32_t seed;
    uint64_t frame;                 /* frames delivered */
    uint64_t seg_first_frame[AG_MAX_SEGS];
    double lp, lp2, phase;
    int16_t *clip;
    uint32_t clip_n;
    double clip_rms_db;
    uint64_t sample;                /* sample index inside the current stretch */
} ag_t;

/* Returns false if the voice file cannot be read. `ag_free` releases it. */
bool ag_init(ag_t *g, const ag_seg_t *segs, int n, uint32_t seed);
void ag_free(ag_t *g);
bool ag_next(ag_t *g, int16_t out[MF_FRAME_SAMPLES]);
/* The frame in which the voice's first word starts in stretch `i` (the first run of the clip). */
uint64_t ag_onset_frame(const ag_t *g, int i);
uint64_t ag_total_frames(const ag_t *g);

#endif
