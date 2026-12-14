#include "simcard.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "mf_crc32.h"

struct simnode {
    uint64_t sector;
    uint8_t data[MF_SECTOR];
    simnode_t *next;
};

struct sim_undo {
    uint64_t sector;
    bool existed;
    uint8_t old[MF_SECTOR];
};

static simnode_t *find(const simcard_t *c, uint64_t sector)
{
    for (simnode_t *n = c->buckets[sector % c->nbuckets]; n; n = n->next) {
        if (n->sector == sector) {
            return n;
        }
    }
    return NULL;
}

static simnode_t *get(simcard_t *c, uint64_t sector)
{
    simnode_t *n = find(c, sector);

    if (!n) {
        n = calloc(1, sizeof(*n));
        n->sector = sector;
        n->next = c->buckets[sector % c->nbuckets];
        c->buckets[sector % c->nbuckets] = n;
    }
    return n;
}

static void drop(simcard_t *c, uint64_t sector)
{
    for (simnode_t **p = &c->buckets[sector % c->nbuckets]; *p; p = &(*p)->next) {
        if ((*p)->sector == sector) {
            simnode_t *n = *p;

            *p = n->next;
            free(n);
            return;
        }
    }
}

static void restore(simcard_t *c, uint32_t i);

/* The port's job on a board with a switched supply: an access finds the rail off, raises it and initialises the card from cold. */
static void wake(simcard_t *c)
{
    if (c->hw.power && !c->rail_on) {
        c->rail_on = true;
        c->cold_starts++;
    }
}

static int sim_power(void *ctx, bool on)
{
    simcard_t *c = ctx;

    if (on) {
        wake(c);
        return 0;
    }
    if (!c->rail_on) {
        return 0;
    }
    for (uint32_t i = c->nundo; i-- > 0;) {      /* the card's write cache is gone with its supply */
        restore(c, i);
    }
    c->lost_at_power_down += c->nundo;
    c->nundo = 0;
    c->rail_on = false;
    c->power_downs++;
    return 0;
}

static uint64_t sim_sector_count(void *ctx)
{
    wake(ctx);
    return ((simcard_t *)ctx)->sectors;
}

static int sim_read(void *ctx, uint64_t sector, void *buf, uint32_t n)
{
    simcard_t *c = ctx;

    wake(c);
    if (c->dead || !c->present || sector + n > c->sectors) {
        return -EIO;
    }
    for (uint32_t i = 0; i < n; i++) {
        simnode_t *nd = find(c, sector + i);

        if (nd) {
            memcpy((uint8_t *)buf + i * MF_SECTOR, nd->data, MF_SECTOR);
        } else {
            memset((uint8_t *)buf + i * MF_SECTOR, 0, MF_SECTOR);
        }
    }
    c->reads += n;
    return 0;
}

static int sim_write(void *ctx, uint64_t sector, const void *buf, uint32_t n)
{
    simcard_t *c = ctx;

    wake(c);
    if (c->dead || !c->present || sector + n > c->sectors) {
        return -EIO;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (c->fail_after == 0) {
            return -EIO;
        }
        if (c->fail_after > 0) {
            c->fail_after--;
        }
        uint64_t sec = sector + i;

        c->writes++;
        if (sec >= c->discard_from) {
            continue;
        }
        if (c->nundo == c->capundo) {
            c->capundo = c->capundo ? c->capundo * 2 : 256;
            c->undo = realloc(c->undo, c->capundo * sizeof(*c->undo));
        }
        simnode_t *nd = find(c, sec);
        struct sim_undo *u = &c->undo[c->nundo++];

        u->sector = sec;
        u->existed = nd != NULL;
        if (nd) {
            memcpy(u->old, nd->data, MF_SECTOR);
        }
        nd = get(c, sec);
        memcpy(nd->data, (const uint8_t *)buf + i * MF_SECTOR, MF_SECTOR);
    }
    return 0;
}

static int sim_sync(void *ctx)
{
    simcard_t *c = ctx;

    wake(c);
    if (c->dead || !c->present) {
        return -EIO;
    }
    if (c->fail_after == 0) {
        return -EIO;            /* power died before the sync finished: the writes before it are still volatile */
    }
    if (c->fail_after > 0) {
        c->fail_after--;
    }
    c->nundo = 0;               /* everything written so far is durable */
    c->syncs++;
    return 0;
}

static int sim_present(void *ctx)
{
    return ((simcard_t *)ctx)->present ? 1 : 0;
}

static void restore(simcard_t *c, uint32_t i)
{
    struct sim_undo *u = &c->undo[i];

    if (u->existed) {
        memcpy(get(c, u->sector)->data, u->old, MF_SECTOR);
    } else {
        drop(c, u->sector);
    }
}

void sim_init(simcard_t *c, uint64_t sectors)
{
    memset(c, 0, sizeof(*c));
    c->sectors = sectors;
    c->nbuckets = 4093;
    c->buckets = calloc(c->nbuckets, sizeof(*c->buckets));
    c->present = true;
    c->fail_after = -1;
    c->discard_from = UINT64_MAX;
    c->hw = (mf_storage_t){.ctx = c, .sector_count = sim_sector_count, .read = sim_read, .write = sim_write, .sync = sim_sync, .present = NULL};
}

void sim_free(simcard_t *c)
{
    for (uint32_t b = 0; b < c->nbuckets; b++) {
        for (simnode_t *n = c->buckets[b], *next; n; n = next) {
            next = n->next;
            free(n);
        }
    }
    free(c->buckets);
    free(c->undo);
    memset(c, 0, sizeof(*c));
}

void sim_power_cut(simcard_t *c, sim_cut_t mode, uint32_t seed)
{
    uint32_t x = seed * 2654435761u + 1;

    /* walk the unsynced writes newest first so the oldest old contents win when several touched one sector */
    for (uint32_t i = c->nundo; i-- > 0;) {
        bool keep;

        x = x * 1664525u + 1013904223u;
        switch (mode) {
        case CUT_LOSE_ALL:
            keep = false;
            break;
        case CUT_KEEP_ALL:
            keep = true;
            break;
        case CUT_RANDOM:
            keep = (x >> 16) & 1;
            break;
        case CUT_TORN_LAST:
        default:
            keep = true;
            break;
        }
        if (mode == CUT_TORN_LAST && i == c->nundo - 1) {
            /* the last write got half way: its first 256 bytes are new, the rest old */
            uint8_t mix[MF_SECTOR];
            simnode_t *nd = get(c, c->undo[i].sector);

            if (c->undo[i].existed) {
                memcpy(mix, c->undo[i].old, MF_SECTOR);
            } else {
                memset(mix, 0, MF_SECTOR);
            }
            memcpy(mix, nd->data, MF_SECTOR / 2);
            memcpy(nd->data, mix, MF_SECTOR);
            continue;
        }
        if (!keep) {
            restore(c, i);
        }
    }
    c->nundo = 0;
    c->dead = true;
}

void sim_power_on(simcard_t *c)
{
    c->dead = false;
    c->fail_after = -1;
    c->nundo = 0;
}

void sim_swap(simcard_t *c, simcard_t *other)
{
    simcard_t tmp = *c;

    *c = *other;
    *other = tmp;
    c->hw.ctx = c;
    other->hw.ctx = other;
}

void sim_fill(simcard_t *c, uint8_t v)
{
    uint8_t b[MF_SECTOR];

    memset(b, v, sizeof(b));
    for (uint64_t i = 0; i < 4096 && i < c->sectors; i++) {
        memcpy(get(c, i)->data, b, MF_SECTOR);
    }
    c->nundo = 0;
}

uint32_t sim_checksum(const simcard_t *c)
{
    uint32_t sum = 0;

    for (uint32_t b = 0; b < c->nbuckets; b++) {
        for (simnode_t *n = c->buckets[b]; n; n = n->next) {
            sum += mf_crc32((uint32_t)n->sector, n->data, MF_SECTOR);
        }
    }
    return sum;
}

void sim_enable_detect(simcard_t *c)
{
    c->hw.present = sim_present;
}

void sim_enable_rail(simcard_t *c)
{
    c->hw.power = sim_power;
    c->rail_on = true;
}
