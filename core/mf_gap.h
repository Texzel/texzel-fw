/*
 * Gap counter of the audio path: how many 16 kHz samples never reached the application, from the continuity of the 20 ms blocks.
 *
 * The microphone's DMA (or PDM) delivers one block every 20 ms. The port stamps each block with the time it arrived (mf_gap_block). A block
 * that comes a whole number of periods late is a gap of that many blocks: the driver overran and dropped them. A block that arrives early
 * after a gap is a late block queued behind a stall (the reader was slow, nothing was lost): it gives the blocks back. A block the port
 * itself had to drop (its queue was full, the block was short) is added with mf_gap_dropped. A stream that goes quiet is caught when the
 * microphone is stopped (mf_gap_stop).
 *
 * The count is exact when the stamps are the times of the DMA interrupts. A reader that is held up for more than half a period before it
 * stamps a block can make a late block look like a lost one, off by one block, and a following burst gives it back.
 *
 * Plain C, no platform header. Not thread safe: one writer (the thread that stamps blocks), and the totals are read with the microphone stopped.
 */
#ifndef MF_GAP_H
#define MF_GAP_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_hal.h"

#define MF_GAP_BLOCK_US 20000                 /* a block's period */
#define MF_GAP_BLOCK_SAMPLES MF_FRAME_SAMPLES

typedef struct {
    uint32_t blocks;                          /* blocks stamped */
    uint32_t lost;                            /* samples lost, the open event included */
    uint32_t gaps;                            /* events, the open one included */
    uint32_t longest;                         /* the longest closed event */
    uint32_t open;                            /* samples of the latest event: it can still grow (adjacent drops) or be given back */
    bool open_late_blocks;                    /* the latest event came from the time stamps, so a burst may give it back */
    bool anchored;                            /* the phase of the block grid is known */
    bool prev_dropped, cur_dropped;           /* the port dropped the previous / this block */
    int64_t next_us;                          /* when the next block is due */
} mf_gap_t;

void mf_gap_init(mf_gap_t *g);

/* The microphone starts again: the time it was off is not a gap, the totals are kept. */
void mf_gap_restart(mf_gap_t *g);

/* A block arrived at t_us (any steady microsecond clock). */
void mf_gap_block(mf_gap_t *g, int64_t t_us);

/* The block that mf_gap_block was just called for was dropped by the port (its queue was full, or it was short): `samples` never reach the
 * application. Drops of consecutive blocks are one gap. */
void mf_gap_dropped(mf_gap_t *g, uint32_t samples);

/* The microphone stops at t_us: blocks that were due and never came are lost. */
void mf_gap_stop(mf_gap_t *g, int64_t t_us);

void mf_gap_get(const mf_gap_t *g, mf_audio_gaps_t *out);

#endif
