/*
 * The pre-roll: the last 1 to 5 s of audio, kept after encoding, so the first words are never lost however long detection takes.
 *
 * Held as Opus packets (about 4 KB a second, about 12 KB for 3 s) rather than as raw audio (96 KB for 3 s, too much next to Bluetooth and
 * Opus on a chip with 256 KB). When the detector fires, the recorder writes the pre-roll first and then the live packets. A memo has no
 * pre-roll: it starts at the press (priority plan 2.1), so the end of the conversation is never read twice.
 *
 * Records are [u32 frame number][u16 length][bytes]. The caller supplies the memory.
 */
#ifndef MF_PREROLL_H
#define MF_PREROLL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t head;                   /* where the oldest record starts */
    size_t used;
    uint32_t count;
    uint32_t max_packets;          /* the length of the pre-roll, in 20 ms packets */
} mf_preroll_t;

void mf_preroll_init(mf_preroll_t *p, uint8_t *buf, size_t cap);
/* Seconds kept, 1 to 5. Takes effect on the next push. */
void mf_preroll_set_seconds(mf_preroll_t *p, uint8_t seconds);
void mf_preroll_push(mf_preroll_t *p, uint32_t frame, const uint8_t *packet, uint16_t len);
uint32_t mf_preroll_count(const mf_preroll_t *p);
/* Take the oldest packet. False when empty. `cap` is the room in `out`. */
bool mf_preroll_pop(mf_preroll_t *p, uint32_t *frame, uint8_t *out, uint16_t cap, uint16_t *len);
void mf_preroll_clear(mf_preroll_t *p);

#endif
