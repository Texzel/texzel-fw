#include "mf_xfer.h"

#include <errno.h>
#include <string.h>

#include "mf_crc32.h"

static void put16(uint8_t *b, uint16_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *b, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        b[i] = (uint8_t)(v >> (8 * i));
    }
}

static uint16_t get16(const uint8_t *b)
{
    return (uint16_t)(b[0] | (b[1] << 8));
}

static uint32_t get32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

void mf_xfer_cancel(mf_xfer_t *x)
{
    x->active = false;
}

void mf_xfer_start(mf_xfer_t *x, mf_store_t *store, uint32_t rec, uint32_t seq, uint32_t offset, uint32_t length, uint16_t chunk, uint16_t tag)
{
    mf_seg_t g;
    int r;

    memset(x, 0, sizeof(*x));
    x->store = store;
    x->rec = rec;
    x->seq = seq;
    x->tag = tag;
    x->offset = offset;
    x->chunk = chunk < MF_XFER_CHUNK_MIN ? (uint16_t)MF_XFER_CHUNK_MIN : chunk > MF_XFER_CHUNK_MAX ? (uint16_t)MF_XFER_CHUNK_MAX : chunk;
    r = mf_store_find(store, rec, seq, &g);
    if (r < 0 || (g.flags & MF_SEGF_DROPPED)) {
        x->status = MF_READ_GONE;
        return;
    }
    if (g.flags & MF_SEGF_OPEN) {
        x->status = MF_READ_NOT_CLOSED;
        return;
    }
    x->size = g.length_bytes;
    if (offset > g.length_bytes || length == 0 || length > MF_XFER_RANGE_MAX) {
        x->status = MF_READ_BAD_RANGE;
        return;
    }
    x->length = length > g.length_bytes - offset ? g.length_bytes - offset : length;
    x->next = offset;
    x->status = MF_READ_OK;
    x->active = true;
}

int mf_xfer_next(mf_xfer_t *x, uint8_t *buf, size_t cap)
{
    uint32_t end, n;
    uint8_t flags = 0;
    int r;

    if (!x->active) {
        return 0;
    }
    end = x->offset + x->length;
    if (x->next >= end && x->length > 0) {
        x->active = false;
        return 0;
    }
    n = end - x->next;
    if (n > x->chunk) {
        n = x->chunk;
    }
    if (cap < MF_XFER_OVERHEAD + n) {
        return -ENOSPC;
    }
    if (n > 0) {
        r = mf_store_read(x->store, x->rec, x->seq, x->next, buf + MF_XFER_HEADER, n);
        if (r < 0 || (uint32_t)r != n) {
            x->active = false;
            return r < 0 ? r : -EIO;
        }
    }
    if (x->next + n >= end) {
        flags |= MF_XFER_F_RANGE_END;
    }
    if (x->next + n >= x->size) {
        flags |= MF_XFER_F_SEG_END;
    }
    buf[0] = MF_XFER_TYPE_CHUNK;
    buf[1] = flags;
    put16(buf + 2, x->tag);
    put32(buf + 4, x->next);
    put16(buf + 8, (uint16_t)n);
    put32(buf + MF_XFER_HEADER + n, mf_crc32(0, buf, MF_XFER_HEADER + n));
    x->next += n;
    if (flags & MF_XFER_F_RANGE_END) {
        x->active = false;
    }
    return (int)(MF_XFER_OVERHEAD + n);
}

int mf_xfer_parse(const uint8_t *buf, size_t len, mf_xfer_frame_t *f)
{
    uint16_t n;

    if (len < MF_XFER_OVERHEAD || buf[0] != MF_XFER_TYPE_CHUNK) {
        return -EBADMSG;
    }
    n = get16(buf + 8);
    if (len != MF_XFER_OVERHEAD + (size_t)n) {
        return -EBADMSG;
    }
    if (get32(buf + MF_XFER_HEADER + n) != mf_crc32(0, buf, MF_XFER_HEADER + n)) {
        return -EILSEQ;
    }
    f->type = buf[0];
    f->flags = buf[1];
    f->tag = get16(buf + 2);
    f->offset = get32(buf + 4);
    f->length = n;
    f->payload = buf + MF_XFER_HEADER;
    return 0;
}
