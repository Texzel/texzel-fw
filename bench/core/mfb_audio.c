#include "mfb_audio.h"

#include <math.h>

#define PI_F 3.14159265f
#define RATE 16000.0f

void mfb_analyze(const int16_t pcm[MF_FRAME_SAMPLES], mfb_frame_t *f)
{
    /* Goertzel at 1 kHz: 320 samples hold exactly 20 cycles, so there is no leakage and the bin is exact */
    const float w = 2.0f * PI_F * (float)MFB_TONE_HZ / RATE, c = 2.0f * cosf(w);
    float s1 = 0.0f, s2 = 0.0f, sum = 0.0f, sq = 0.0f;
    int32_t peak = 0;

    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        float x = (float)pcm[i], s0 = x + c * s1 - s2;
        int32_t a = pcm[i] < 0 ? -(int32_t)pcm[i] : (int32_t)pcm[i];

        s2 = s1;
        s1 = s0;
        sum += x;
        sq += x * x;
        peak = a > peak ? a : peak;
    }
    float power = s1 * s1 + s2 * s2 - c * s1 * s2;                    /* |X|^2 */
    float amp = 2.0f * sqrtf(power > 0.0f ? power : 0.0f) / (float)MF_FRAME_SAMPLES;
    float mean_sq = sq / (float)MF_FRAME_SAMPLES;

    f->mean = sum / (float)MF_FRAME_SAMPLES;
    f->rms = sqrtf(mean_sq);
    f->peak = peak;
    f->tone_rms = amp / 1.41421356f;
    f->tone_frac = mean_sq > 0.0f ? (f->tone_rms * f->tone_rms) / mean_sq : 0.0f;
    if (f->tone_frac > 1.0f) {
        f->tone_frac = 1.0f;
    }
}

int32_t mfb_dbfs_milli(float level)
{
    float db = level > 0.0f ? 20.0f * log10f(level / 32768.0f) : -120.0f;

    if (db < -120.0f) {
        db = -120.0f;
    }
    return (int32_t)(db * 1000.0f + (db < 0.0f ? -0.5f : 0.5f));
}

bool mfb_tone_present(const mfb_frame_t *f, float noise_rms)
{
    return f->tone_frac > 0.6f && f->rms > 8.0f * (noise_rms > 1.0f ? noise_rms : 1.0f);      /* 18 dB over the room */
}

void mfb_synth_frame(uint32_t n, int16_t pcm[MF_FRAME_SAMPLES])
{
    static const float formant[12] = {1.0f, 0.9f, 0.7f, 0.5f, 0.55f, 0.4f, 0.3f, 0.25f, 0.2f, 0.15f, 0.1f, 0.08f};
    uint32_t noise = 0x9E3779B9u ^ (n * 2654435761u);

    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        float t = (float)(n * MF_FRAME_SAMPLES + i) / RATE, x = 0.0f;
        float env = 0.55f + 0.45f * sinf(2.0f * PI_F * 4.0f * t);     /* about four syllables a second */

        for (unsigned k = 0; k < 12; k++) {
            x += formant[k] * sinf(2.0f * PI_F * 140.0f * (float)(k + 1) * t) / (float)(k + 1);
        }
        noise = noise * 1664525u + 1013904223u;
        x = x * env * 6000.0f + (float)((int32_t)(noise >> 20) % 129 - 64);
        pcm[i] = (int16_t)(x > 32000.0f ? 32000.0f : x < -32000.0f ? -32000.0f : x);
    }
}
