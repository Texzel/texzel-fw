#include "audiogen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
#define LOOP_GAP_SAMPLES 8000u          /* half a second between runs of the voice */

static double uniform(ag_t *g)
{
    g->seed ^= g->seed << 13;
    g->seed ^= g->seed >> 17;
    g->seed ^= g->seed << 5;
    return (double)g->seed / 4294967296.0 - 0.5;
}

static double gauss(ag_t *g)
{
    return (uniform(g) + uniform(g) + uniform(g)) * 2.0;          /* variance 1/3 * 4 / ... close enough: scaled by the caller */
}

bool ag_init(ag_t *g, const ag_seg_t *segs, int n, uint32_t seed)
{
    FILE *f;
    char path[1024];
    uint64_t at = 0;

    *g = (ag_t){0};
    g->seed = seed ? seed : 1;
    g->n = n;
    for (int i = 0; i < n; i++) {
        g->segs[i] = segs[i];
        g->seg_first_frame[i] = at;
        at += (uint64_t)llround(segs[i].seconds * 50.0);
    }
    snprintf(path, sizeof(path), "%s/audio/jfk_16k.raw", MF_FIXTURE_DIR);
    f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long bytes = ftell(f);

    fseek(f, 0, SEEK_SET);
    g->clip_n = (uint32_t)(bytes / 2);
    g->clip = malloc((size_t)bytes);
    if (fread(g->clip, 2, g->clip_n, f) != g->clip_n) {
        fclose(f);
        return false;
    }
    fclose(f);
    double ms = 0;

    for (uint32_t i = 0; i < g->clip_n; i++) {
        ms += (double)g->clip[i] * g->clip[i];
    }
    g->clip_rms_db = 10.0 * log10(ms / g->clip_n / (32768.0 * 32768.0));
    return true;
}

void ag_free(ag_t *g)
{
    free(g->clip);
    g->clip = NULL;
}

uint64_t ag_total_frames(const ag_t *g)
{
    return g->seg_first_frame[g->n - 1] + (uint64_t)llround(g->segs[g->n - 1].seconds * 50.0);
}

uint64_t ag_onset_frame(const ag_t *g, int i)
{
    return g->seg_first_frame[i] + AG_JFK_ONSET_FRAME;
}

static double noise_sample(ag_t *g, const ag_seg_t *s, uint64_t t)
{
    double rms = pow(10.0, s->noise_dbfs / 20.0) * 32768.0;
    double x = gauss(g);                  /* unit-ish variance: gauss() has variance 1 */
    double sec = (double)t / 16000.0;

    switch (s->kind) {
    case AG_STREET: {
        /* low pass traffic noise with a slow swell (a car passing: plus or minus 3 dB over 11 s) */
        const double a = 1.0 - exp(-2.0 * PI * 700.0 / 16000.0);

        g->lp += a * (x - g->lp);
        double norm = sqrt(a / (2.0 - a));
        double swell = 1.0 + 0.4 * sin(2.0 * PI * sec / 11.0);

        return g->lp / norm * rms * swell / 1.08;
    }
    case AG_CAR: {
        /* engine harmonics from 85 Hz under road noise; nearly all the energy is below 300 Hz */
        double eng = 0.0, e2 = 0.0;

        for (int k = 1; k <= 6; k++) {
            double amp = 1.0 / pow((double)k, 1.2);

            eng += amp * sin(2.0 * PI * 85.0 * k * sec + 0.3 * k);
            e2 += amp * amp / 2.0;
        }
        const double a = 1.0 - exp(-2.0 * PI * 1200.0 / 16000.0);

        g->lp2 += a * (x - g->lp2);
        double road = g->lp2 / sqrt(a / (2.0 - a));

        return rms * (eng / sqrt(e2) * 0.95 + road * 0.25);
    }
    default:
        return x * rms + sin(2.0 * PI * 50.0 * sec) * rms * 0.15;      /* a quiet room: a little hiss and mains hum */
    }
}

bool ag_next(ag_t *g, int16_t out[MF_FRAME_SAMPLES])
{
    if (g->cur >= g->n) {
        return false;
    }
    const ag_seg_t *s = &g->segs[g->cur];
    uint64_t seg_frames = (uint64_t)llround(s->seconds * 50.0);
    uint64_t in_seg = g->frame - g->seg_first_frame[g->cur];
    double vgain = s->speech_dbfs != 0.0 ? pow(10.0, (s->speech_dbfs - g->clip_rms_db) / 20.0) : 0.0;
    uint32_t run = g->clip_n + LOOP_GAP_SAMPLES;

    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        uint64_t t = in_seg * MF_FRAME_SAMPLES + i;
        double v = noise_sample(g, s, t);

        if (vgain != 0.0) {
            uint32_t pos = (uint32_t)(t % run);

            if (pos < g->clip_n) {
                v += (double)g->clip[pos] * vgain;
            }
        }
        if (v > 32767.0) {
            v = 32767.0;
        }
        if (v < -32768.0) {
            v = -32768.0;
        }
        out[i] = (int16_t)lrint(v);
    }
    g->frame++;
    if (in_seg + 1 >= seg_frames) {
        g->cur++;
    }
    return true;
}
