#include "mf_vad.h"

#include <math.h>
#include <string.h>

#define PI_F 3.14159265f
#define SAMPLE_RATE 16000.0f

#define WARMUP_FRAMES 50u               /* the first second sets the background quickly in both directions */
#define ALPHA_WARMUP 0.1f
#define ALPHA_DOWN 0.02f                /* a time constant of about 1 s at 50 frames a second */
#define ALPHA_UP 0.0025f                /* about 8 s */
#define CEILING_DB (-28.0f)             /* the background estimate never goes above this */
#define BAND_RATIO_MIN 0.30f            /* share of the energy inside the speech band */
#define MOD_MIN 1.2f                    /* dB of envelope movement at 3 to 6 Hz */
#define ONSET_NET 12                    /* net voiced frames (a leaky count) before recording starts: 240 to 300 ms of sound */
#define HYSTERESIS_DB 3.0f
#define FREEZE_GRACE_FRAMES 100u        /* the first 2 s of activity never teach the background, modulated or not */
#define SILENCE_DB (-96.0f)

typedef struct {
    float b0, b1, b2, a1, a2;
} biquad_t;

static biquad_t HP, LP;
static bool coefs_ready;

static void design(biquad_t *q, bool high, float fc)
{
    float w = 2.0f * PI_F * fc / SAMPLE_RATE, cw = cosf(w), alpha = sinf(w) / (2.0f * 0.70710678f), a0 = 1.0f + alpha;

    if (high) {
        q->b0 = (1.0f + cw) / 2.0f / a0;
        q->b1 = -(1.0f + cw) / a0;
        q->b2 = q->b0;
    } else {
        q->b0 = (1.0f - cw) / 2.0f / a0;
        q->b1 = (1.0f - cw) / a0;
        q->b2 = q->b0;
    }
    q->a1 = -2.0f * cw / a0;
    q->a2 = (1.0f - alpha) / a0;
}

void mf_vad_init(mf_vad_t *v)
{
    memset(v, 0, sizeof(*v));
    v->floor_db = SILENCE_DB;
    if (!coefs_ready) {
        design(&HP, true, 300.0f);
        design(&LP, false, 3400.0f);
        coefs_ready = true;
    }
    for (unsigned i = 0; i < MF_VAD_FPS; i++) {
        v->level_hist[i] = SILENCE_DB;
    }
}

#define RELEARN_FRAMES (5u * MF_VAD_FPS)   /* a motion hint speeds the background estimate up for 5 s */

void mf_vad_relearn(mf_vad_t *v)
{
    if (!v->active) {
        v->relearn_left = RELEARN_FRAMES;
    }
}

void mf_vad_resume(mf_vad_t *v)
{
    memset(v->z1, 0, sizeof(v->z1));
    for (unsigned i = 0; i < MF_VAD_FPS; i++) {
        v->level_hist[i] = v->floor_db;
    }
    v->onset_cnt = 0;
    v->last_voiced = v->last_rejected_band = false;
}

static float step(const biquad_t *q, float z[2], float x)
{
    /* transposed direct form II */
    float y = q->b0 * x + z[0];

    z[0] = q->b1 * x - q->a1 * y + z[1];
    z[1] = q->b2 * x - q->a2 * y;
    return y;
}

static float to_db(float mean_square)
{
    float d = 10.0f * log10f(mean_square / (32768.0f * 32768.0f) + 1e-10f);

    return d < SILENCE_DB ? SILENCE_DB : d;
}

/* The strongest movement of the last second's level at 3, 4, 5 and 6 Hz (a Goertzel on 50 values at 50 per second). */
static float modulation(const mf_vad_t *v)
{
    float best = 0.0f, mean = 0.0f;
    const unsigned n = MF_VAD_FPS;

    for (unsigned i = 0; i < n; i++) {
        mean += v->level_hist[i];
    }
    mean /= (float)n;
    for (unsigned k = 3; k <= 6; k++) {
        float w = 2.0f * PI_F * (float)k / (float)n, c = 2.0f * cosf(w), s1 = 0.0f, s2 = 0.0f;

        for (unsigned i = 0; i < n; i++) {
            unsigned idx = (v->hist_n + i) % n;       /* oldest first */
            float s0 = (v->level_hist[idx] - mean) + c * s1 - s2;

            s2 = s1;
            s1 = s0;
        }
        float mag = sqrtf(s1 * s1 + s2 * s2 - c * s1 * s2) * 2.0f / (float)n;

        if (mag > best) {
            best = mag;
        }
    }
    return best;
}

void mf_vad_frame(mf_vad_t *v, const int16_t pcm[MF_FRAME_SAMPLES], uint8_t threshold_db, uint8_t hangover_s, mf_vad_out_t *out)
{
    float band = 0.0f, total = 0.0f;

    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        float x = (float)pcm[i];
        float y = step(&LP, v->z1[1], step(&HP, v->z1[0], x));

        band += y * y;
        total += x * x;
    }
    band /= (float)MF_FRAME_SAMPLES;
    total /= (float)MF_FRAME_SAMPLES;
    float level = to_db(band);
    float ratio = total > 1.0f ? band / total : 0.0f;

    v->level_hist[v->hist_n % MF_VAD_FPS] = level;
    v->hist_n++;
    v->mod_score = v->frames >= MF_VAD_FPS ? modulation(v) : 0.0f;
    bool modulated = v->mod_score >= MOD_MIN;

    /* the background: quick down, slow up, frozen while speech is present, with a ceiling */
    if (v->frames < WARMUP_FRAMES) {
        v->floor_db = v->frames == 0 ? level : v->floor_db + ALPHA_WARMUP * (level - v->floor_db);
    } else if (level < v->floor_db) {
        v->floor_db += (v->relearn_left ? ALPHA_WARMUP : ALPHA_DOWN) * (level - v->floor_db);
    } else {
        bool frozen = v->active && (v->active_frames < FREEZE_GRACE_FRAMES || modulated);

        if (!frozen) {
            v->floor_db += (v->relearn_left && !v->active ? ALPHA_WARMUP : ALPHA_UP) * (level - v->floor_db);
        }
    }
    if (v->relearn_left) {
        v->relearn_left--;
    }
    if (v->floor_db > CEILING_DB) {
        v->floor_db = CEILING_DB;
    }
    v->frames++;

    float margin = (float)threshold_db - (v->active ? HYSTERESIS_DB : 0.0f);
    bool voiced = v->frames > WARMUP_FRAMES && (level - v->floor_db) >= margin && ratio >= BAND_RATIO_MIN;
    bool was_active = v->active;

    out->rejected_band = v->frames > WARMUP_FRAMES && (level - v->floor_db) >= margin && ratio < BAND_RATIO_MIN;

    if (!v->active) {
        if (voiced) {
            v->onset_cnt++;
        } else if (v->onset_cnt) {
            v->onset_cnt--;
        }
        if (v->onset_cnt >= ONSET_NET) {
            v->active = true;
            v->active_frames = 0;
            v->hang_left = (uint32_t)hangover_s * MF_VAD_FPS;
        }
    } else {
        v->active_frames++;
        if (voiced) {
            v->hang_left = (uint32_t)hangover_s * MF_VAD_FPS;
        } else if (v->hang_left) {
            v->hang_left--;
        }
        if (!v->hang_left) {
            v->active = false;
            v->onset_cnt = 0;
        }
    }
    out->voiced = voiced;
    out->active = v->active;
    out->onset = v->active && !was_active;
    out->level_db = level;
    out->floor_db = v->floor_db;
    out->mod_score = v->mod_score;
    v->last_voiced = voiced;
    v->last_rejected_band = out->rejected_band;
}
