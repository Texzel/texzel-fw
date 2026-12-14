#include "mf_preroll.h"

#include <string.h>

#define HDR 6u

static void put_at(mf_preroll_t *p, size_t off, const void *src, size_t n)
{
    const uint8_t *s = src;

    for (size_t i = 0; i < n; i++) {
        p->buf[(off + i) % p->cap] = s[i];
    }
}

static void get_at(const mf_preroll_t *p, size_t off, void *dst, size_t n)
{
    uint8_t *d = dst;

    for (size_t i = 0; i < n; i++) {
        d[i] = p->buf[(off + i) % p->cap];
    }
}

void mf_preroll_init(mf_preroll_t *p, uint8_t *buf, size_t cap)
{
    memset(p, 0, sizeof(*p));
    p->buf = buf;
    p->cap = cap;
    p->max_packets = 150;          /* 3 s */
}

void mf_preroll_set_seconds(mf_preroll_t *p, uint8_t seconds)
{
    if (seconds < 1) {
        seconds = 1;
    }
    if (seconds > 5) {
        seconds = 5;
    }
    p->max_packets = (uint32_t)seconds * 50u;
}

static void drop_oldest(mf_preroll_t *p)
{
    uint8_t h[HDR];

    get_at(p, p->head, h, HDR);
    size_t n = HDR + ((size_t)h[4] | ((size_t)h[5] << 8));

    p->head = (p->head + n) % p->cap;
    p->used -= n;
    p->count--;
}

void mf_preroll_push(mf_preroll_t *p, uint32_t frame, const uint8_t *packet, uint16_t len)
{
    uint8_t h[HDR] = {(uint8_t)frame, (uint8_t)(frame >> 8), (uint8_t)(frame >> 16), (uint8_t)(frame >> 24), (uint8_t)len, (uint8_t)(len >> 8)};
    size_t need = HDR + len;

    if (need > p->cap) {
        return;
    }
    while (p->count >= p->max_packets || p->used + need > p->cap) {
        drop_oldest(p);                    /* the oldest second goes first */
    }
    size_t at = (p->head + p->used) % p->cap;

    put_at(p, at, h, HDR);
    put_at(p, at + HDR, packet, len);
    p->used += need;
    p->count++;
}

uint32_t mf_preroll_count(const mf_preroll_t *p)
{
    return p->count;
}

bool mf_preroll_pop(mf_preroll_t *p, uint32_t *frame, uint8_t *out, uint16_t cap, uint16_t *len)
{
    uint8_t h[HDR];

    if (!p->count) {
        return false;
    }
    get_at(p, p->head, h, HDR);
    uint16_t n = (uint16_t)(h[4] | (h[5] << 8));

    if (n > cap) {
        return false;
    }
    *frame = (uint32_t)h[0] | ((uint32_t)h[1] << 8) | ((uint32_t)h[2] << 16) | ((uint32_t)h[3] << 24);
    get_at(p, p->head + HDR, out, n);
    *len = n;
    drop_oldest(p);
    return true;
}

void mf_preroll_clear(mf_preroll_t *p)
{
    p->head = p->used = 0;
    p->count = 0;
}
