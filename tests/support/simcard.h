/*
 * A simulated card for the host tests, with the failures a real one has.
 *
 *  - Sparse: a 64 GB card costs memory only for the sectors written.
 *  - Writes are volatile until sync. A power cut then keeps none, all, a random half, or all but a torn last sector of what was written
 *    since the last sync, which is what a card with a write cache does. The firmware's ordering (bytes, sync, cursor) has to hold under
 *    every one of them.
 *  - It can be pulled and reinserted, swapped for another, fail writes from the Nth one on, and discard the data of a large card
 *    (sectors from a floor up are counted but not kept) for capacity tests that would otherwise need gigabytes.
 */
#ifndef SIMCARD_H
#define SIMCARD_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_hal.h"

typedef enum { CUT_LOSE_ALL, CUT_KEEP_ALL, CUT_RANDOM, CUT_TORN_LAST } sim_cut_t;

typedef struct simnode simnode_t;

typedef struct {
    uint64_t sectors;
    simnode_t **buckets;
    uint32_t nbuckets;
    struct sim_undo *undo;
    uint32_t nundo, capundo;
    bool present;
    bool has_detect;
    bool dead;                      /* power was cut: every access fails until sim_power_on */
    int64_t fail_after;             /* -1 never; N: the Nth write from now returns -EIO, and so does every later one */
    uint64_t discard_from;          /* sectors from here up are not stored (reads give zeros); UINT64_MAX keeps everything */
    uint64_t writes, reads, syncs;
    bool rail_on;                   /* the card's supply, once sim_enable_rail has given the card one (the Clip's LDO2) */
    uint32_t power_downs, cold_starts;   /* supply cut by the firmware; accesses that found the supply off and started the card from cold */
    uint32_t lost_at_power_down;    /* sectors written but not synced when the supply was cut: they are gone, as on a real card */
    mf_storage_t hw;
} simcard_t;

void sim_init(simcard_t *c, uint64_t sectors);
void sim_free(simcard_t *c);
void sim_power_cut(simcard_t *c, sim_cut_t mode, uint32_t seed);
void sim_power_on(simcard_t *c);
void sim_enable_detect(simcard_t *c);                    /* a board with a card detect line */
/* A board whose card supply the firmware switches (mf_storage_t.power). Cutting it drops what was not synced; any access while it is off
 * starts the card from cold, as the Zephyr port does. */
void sim_enable_rail(simcard_t *c);
void sim_swap(simcard_t *c, simcard_t *other);          /* take the other card's contents (a different card inserted) */
void sim_fill(simcard_t *c, uint8_t v);                  /* a card that carries something else, or a blank 0xFF one */
/* Copy of the card's stored sectors, for comparing two runs. Returns a checksum over every stored sector. */
uint32_t sim_checksum(const simcard_t *c);

#endif
