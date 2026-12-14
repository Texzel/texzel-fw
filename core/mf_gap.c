#include "mf_gap.h"

#include <string.h>

#define P ((int64_t)MF_GAP_BLOCK_US)
#define S MF_GAP_BLOCK_SAMPLES

void mf_gap_init(mf_gap_t *g)
{
    memset(g, 0, sizeof(*g));
}

/* The latest event can no longer grow or be given back: it counts towards the longest. */
static void close_event(mf_gap_t *g)
{
    if (g->open > g->longest) {
        g->longest = g->open;
    }
    g->open = 0;
    g->open_late_blocks = false;
}

static void open_event(mf_gap_t *g, uint32_t samples, bool late_blocks)
{
    close_event(g);
    g->gaps++;
    g->lost += samples;
    g->open = samples;
    g->open_late_blocks = late_blocks;
}

void mf_gap_restart(mf_gap_t *g)
{
    close_event(g);
    g->anchored = false;
    g->prev_dropped = false;
    g->cur_dropped = false;
}

void mf_gap_block(mf_gap_t *g, int64_t t_us)
{
    int64_t d;

    g->blocks++;
    g->prev_dropped = g->cur_dropped;
    g->cur_dropped = false;
    if (!g->anchored) {
        g->anchored = true;
        g->next_us = t_us + P;
        return;
    }
    d = t_us - g->next_us;
    if (d >= P / 2) {                                          /* whole periods late: blocks that never came */
        uint32_t m = (uint32_t)((d + P / 2) / P);

        open_event(g, m * S, true);
        g->next_us += (int64_t)(m + 1) * P + (d - (int64_t)m * P) / 16;
    } else if (d <= -P / 2 && g->open_late_blocks && g->open > 0) {   /* early after a gap: queued behind a stall, not lost */
        uint32_t m = (uint32_t)((-d + P / 2) / P), have = g->open / S;

        m = m < have ? m : have;
        g->open -= m * S;
        g->lost -= m * S;
        if (g->open == 0) {
            g->gaps--;
            g->open_late_blocks = false;
        }
        g->next_us += (int64_t)(1 - (int64_t)m) * P;
    } else {
        g->next_us += P + d / 16;                              /* on time: follow the clock's phase slowly */
    }
}

void mf_gap_dropped(mf_gap_t *g, uint32_t samples)
{
    if (samples == 0) {
        return;
    }
    if (g->prev_dropped && g->open > 0 && !g->open_late_blocks) {
        g->open += samples;
        g->lost += samples;
    } else {
        open_event(g, samples, false);
    }
    g->cur_dropped = true;
}

void mf_gap_stop(mf_gap_t *g, int64_t t_us)
{
    if (g->anchored && t_us - g->next_us >= P / 2) {
        open_event(g, (uint32_t)((t_us - g->next_us + P / 2) / P) * S, false);
    }
    mf_gap_restart(g);
}

void mf_gap_get(const mf_gap_t *g, mf_audio_gaps_t *out)
{
    out->blocks = g->blocks;
    out->lost_samples = g->lost;
    out->gaps = g->gaps;
    out->longest_gap_samples = g->open > g->longest ? g->open : g->longest;
}
