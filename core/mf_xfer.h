/*
 * Segment byte transfer: how a relay reads the audio of a closed segment off a wearable.
 *
 * The relay asks for a range with the `read_segment` command (JSON, protocol commands) and the device answers with a `segment_read`
 * note (JSON) and then binary chunk frames on the data characteristic. The bytes are the stored bytes of the segment, packet headers
 * included: the segment's sha256 in its index entry is the hash of exactly these.
 *
 *   frame, little endian
 *     0  u8   type      1 = chunk
 *     1  u8   flags     bit 0: last frame of the requested range, bit 1: the range ends at the end of the segment
 *     2  u16  tag       the relay's tag from the command; frames of another tag are stale and dropped
 *     4  u32  offset    of the first payload byte inside the segment
 *     8  u16  length    payload bytes
 *     10      payload
 *     10+len  u32 crc   CRC 32 IEEE (mf_crc32, seed 0) over everything before it
 *
 *   resume    The device keeps nothing between transfers. A relay that lost the link (or one chunk, or saw a bad CRC) asks again with
 *             `offset` set to the first byte it does not hold, and keeps the bytes it already verified.
 *   confirm   Reading deletes nothing. The relay verifies the sha256 of the whole segment, sends mark_sent, hands the audio to the server,
 *             and only the server's confirmation (the `confirm` command) lets the device free the audio. Both commands are answered with
 *             an `ack` note naming the segments, so a lost write is seen and repeated; a repeat is harmless.
 *
 * Pure C: the port moves the frames, the core makes and checks them.
 */
#ifndef MF_XFER_H
#define MF_XFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mf_store.h"

#define MF_XFER_TYPE_CHUNK 1u
#define MF_XFER_HEADER 10u
#define MF_XFER_TRAILER 4u
#define MF_XFER_OVERHEAD (MF_XFER_HEADER + MF_XFER_TRAILER)
#define MF_XFER_CHUNK_MIN 16u
#define MF_XFER_CHUNK_MAX 512u
#define MF_XFER_RANGE_MAX 4194304u         /* one request; a longer segment takes a second request from where the first ended */
#define MF_XFER_FRAME_MAX (MF_XFER_OVERHEAD + MF_XFER_CHUNK_MAX)

#define MF_XFER_F_RANGE_END 0x01u
#define MF_XFER_F_SEG_END 0x02u

typedef enum { MF_READ_OK = 0, MF_READ_GONE, MF_READ_NOT_CLOSED, MF_READ_BAD_RANGE } mf_read_status_t;

typedef struct {
    mf_store_t *store;
    bool active;
    uint8_t status;                 /* mf_read_status_t of the last start */
    uint32_t rec, seq;
    uint16_t tag, chunk;
    uint32_t size;                  /* bytes in the segment */
    uint32_t offset;                /* where the range started */
    uint32_t length;                /* bytes in the range, after clamping to the segment's end */
    uint32_t next;                  /* offset of the next frame's payload */
} mf_xfer_t;

/* Start a range. Cancels a transfer in progress. The result is in x->status, x->size, x->offset and x->length (the reply note carries
 * them); only MF_READ_OK makes the transfer active. `length` is clamped to the end of the segment, an offset past the end is
 * MF_READ_BAD_RANGE (an offset equal to the end is not: it asks for nothing and gets an empty range). */
void mf_xfer_start(mf_xfer_t *x, mf_store_t *store, uint32_t rec, uint32_t seq, uint32_t offset, uint32_t length, uint16_t chunk, uint16_t tag);

/* Build the next frame into buf (cap bytes) and advance. Returns the frame length, 0 when the range is complete, or a negative errno
 * (-EIO when the card fails mid segment: the transfer stops and the relay asks again). */
int mf_xfer_next(mf_xfer_t *x, uint8_t *buf, size_t cap);

void mf_xfer_cancel(mf_xfer_t *x);

/* What a relay does with a frame: parse and check it. */
typedef struct {
    uint8_t type, flags;
    uint16_t tag;
    uint32_t offset;
    uint16_t length;
    const uint8_t *payload;         /* points into the buffer given to mf_xfer_parse */
} mf_xfer_frame_t;

/* 0, -EBADMSG for a frame that is too short, of an unknown type or whose length field lies, -EILSEQ for a CRC that does not match. */
int mf_xfer_parse(const uint8_t *buf, size_t len, mf_xfer_frame_t *f);

#endif /* MF_XFER_H */
