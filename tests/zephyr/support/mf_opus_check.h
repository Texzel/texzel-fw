/*
 * What a host test needs to say that Opus packets still carry the audio they were made from: decode them with the same library and
 * compare against the input. Opus is lossy and has a little delay, so the comparison is the best normalised correlation over a few
 * milliseconds of lag, and the level.
 */
#ifndef MF_OPUS_CHECK_H
#define MF_OPUS_CHECK_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <opus.h>

#define MF_CHECK_MAX_LAG 160          /* 10 ms at 16 kHz: the codec's look ahead and the decoder's delay are well inside */

typedef struct {
    double correlation;               /* best over the lags, 1 is the same waveform */
    int lag;
    double level_ratio;               /* output rms over input rms */
} mf_opus_cmp_t;

static inline mf_opus_cmp_t mf_opus_compare(const int16_t *in, const int16_t *out, size_t n)
{
    mf_opus_cmp_t r = {0};
    double e_in = 0, e_out = 0;

    for (size_t i = 0; i < n; i++) {
        e_in += (double)in[i] * in[i];
        e_out += (double)out[i] * out[i];
    }
    r.level_ratio = e_in > 0 ? sqrt(e_out / e_in) : 0;
    for (int lag = 0; lag <= MF_CHECK_MAX_LAG; lag++) {
        double dot = 0, ee = 0;

        for (size_t i = 0; i + lag < n; i++) {
            dot += (double)in[i] * out[i + lag];
            ee += (double)out[i + lag] * out[i + lag];
        }
        double c = (e_in > 0 && ee > 0) ? dot / sqrt(e_in * ee) : 0;

        if (c > r.correlation) {
            r.correlation = c;
            r.lag = lag;
        }
    }
    return r;
}

#endif
