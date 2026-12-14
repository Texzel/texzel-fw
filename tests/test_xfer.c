/* the segment byte transfer (core/mf_xfer.h), the read_segment messages and the final GATT UUIDs, against the fixtures shared with
 * texzel-server (transfer_default.tsv, gatt_uuids.tsv, command_read_segment.json, notification_segment_read.json, notification_ack.json). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fixture.h"
#include "mf_dev.h"
#include "mf_gatt.h"
#include "mf_sha256.h"
#include "mf_xfer.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

static simcard_t card;
static mf_store_t st;
static mf_dev_t dev;
static mf_store_cfg_t cfg = {.memo_bytes = 64 * 1024, .slot_bytes = 32 * 1024};
static mf_seg_t seg;

/* The segment of the shared fixture: packet i has 40 + i % 17 payload bytes, byte j is (i * 31 + j) & 255. */
static void up(void)
{
    mf_capability_t cap = mf_cap_dk2;
    mf_seg_t g = {.rec = 1, .seq = 0, .klass = MF_CLASS_NORMAL, .start = {.clock_ms = 1700000000000ull, .mono_ms = 0}};
    mf_close_t info = {0};

    sim_init(&card, 40000);
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&st));
    strcpy(cap.device_id, "dk2-0001");
    strcpy(cap.fw_version, "0.1.0");
    mf_dev_init(&dev, &st, &cap, 0);
    TEST_ASSERT_EQUAL_INT(0, mf_store_begin(&st, MF_LANE_AMBIENT, &g));
    for (int i = 0; i < 24; i++) {
        uint8_t p[64];
        uint16_t n = (uint16_t)(40 + i % 17);

        for (int j = 0; j < n; j++) {
            p[j] = (uint8_t)(i * 31 + j);
        }
        TEST_ASSERT_EQUAL_INT(0, mf_store_append(&st, MF_LANE_AMBIENT, p, n));
    }
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&st, MF_LANE_AMBIENT, &info, &seg));
}

void setUp(void)
{
    up();
}
void tearDown(void)
{
    sim_free(&card);
}

static int unhex(const char *h, uint8_t *out, int cap)
{
    int n = 0;

    for (; h[0] && h[1] && n < cap; h += 2) {
        unsigned v;

        TEST_ASSERT_EQUAL_INT(1, sscanf((char[]){h[0], h[1], 0}, "%2x", &v));
        out[n++] = (uint8_t)v;
    }
    return n;
}

static char *next_line(char **cur)
{
    char *l = *cur, *nl;

    if (!l || !*l) {
        return NULL;
    }
    nl = strchr(l, '\n');
    if (nl) {
        *nl = 0;
        *cur = nl + 1;
    } else {
        *cur = NULL;
    }
    return l;
}

static const char *status_name(uint8_t s)
{
    static const char *const N[] = {"ok", "gone", "not_closed", "bad_range"};

    return N[s];
}

/* ---------------------------------------------------------------- the shared table */

static void test_the_segment_and_every_read_match_the_shared_table(void)
{
    char *text = strdup(fixture_text("transfer_default.tsv")), *cur = text, *l;
    static uint8_t all[4096];
    mf_sha256_t sha;
    uint8_t digest[32];
    char hex[65];
    int reads = 0;

    while ((l = next_line(&cur))) {
        if (!strncmp(l, "segment ", 8)) {
            unsigned packets, size;
            char want[80];

            TEST_ASSERT_EQUAL_INT(3, sscanf(l, "segment packets=%u size=%u sha256=%79s", &packets, &size, want));
            TEST_ASSERT_EQUAL_UINT32(packets, seg.packets);
            TEST_ASSERT_EQUAL_UINT32(size, seg.length_bytes);
            TEST_ASSERT_EQUAL_INT((int)size, mf_store_read(&st, seg.rec, seg.seq, 0, all, sizeof(all)));
            mf_sha256_init(&sha);
            mf_sha256_update(&sha, all, size);
            mf_sha256_final(&sha, digest);
            mf_sha256_hex(digest, hex);
            TEST_ASSERT_EQUAL_STRING_MESSAGE(want, hex, "the stored bytes hash to the fixture");
        } else if (!strncmp(l, "read ", 5)) {
            unsigned sq, tag, off, len, chunk, size, bytes, frames;
            char status[16];
            mf_xfer_t x;

            TEST_ASSERT_EQUAL_INT(9, sscanf(l, "read seq=%u tag=%u offset=%u length=%u chunk=%u status=%15s size=%u bytes=%u frames=%u",
                                            &sq, &tag, &off, &len, &chunk, status, &size, &bytes, &frames));
            mf_xfer_start(&x, &st, seg.rec, sq, off, len, (uint16_t)chunk, (uint16_t)tag);
            TEST_ASSERT_EQUAL_STRING_MESSAGE(status, status_name(x.status), l);
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(size, x.size, l);
            TEST_ASSERT_EQUAL_UINT32_MESSAGE(bytes, x.length, l);
            for (unsigned i = 0; i < frames; i++) {
                uint8_t want[MF_XFER_FRAME_MAX], got[MF_XFER_FRAME_MAX];
                char *fl = next_line(&cur);
                int wn, gn;

                TEST_ASSERT_NOT_NULL(fl);
                TEST_ASSERT_EQUAL_INT(0, strncmp(fl, "frame ", 6));
                wn = unhex(fl + 6, want, sizeof(want));
                gn = mf_xfer_next(&x, got, sizeof(got));
                TEST_ASSERT_EQUAL_INT_MESSAGE(wn, gn, fl);
                TEST_ASSERT_EQUAL_MEMORY_MESSAGE(want, got, (size_t)wn, fl);
            }
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, mf_xfer_next(&x, (uint8_t[MF_XFER_FRAME_MAX]){0}, MF_XFER_FRAME_MAX), "nothing after the last frame");
            reads++;
        }
    }
    free(text);
    TEST_ASSERT_EQUAL_INT(9, reads);
}

/* ---------------------------------------------------------------- what a relay does with frames */

static void test_a_relay_takes_frames_checks_them_and_resumes_after_a_drop(void)
{
    static uint8_t want[4096], held[4096];
    uint8_t frame[MF_XFER_FRAME_MAX];
    uint32_t have = 0;
    mf_xfer_t x;
    mf_xfer_frame_t f;
    int n, taken = 0;

    TEST_ASSERT_EQUAL_INT((int)seg.length_bytes, mf_store_read(&st, seg.rec, seg.seq, 0, want, sizeof(want)));
    mf_xfer_start(&x, &st, seg.rec, seg.seq, 0, MF_XFER_RANGE_MAX, 100, 1);
    while (taken < 4 && (n = mf_xfer_next(&x, frame, sizeof(frame))) > 0) {      /* the link drops after four frames */
        TEST_ASSERT_EQUAL_INT(0, mf_xfer_parse(frame, (size_t)n, &f));
        TEST_ASSERT_EQUAL_UINT32(have, f.offset);
        memcpy(held + have, f.payload, f.length);
        have += f.length;
        taken++;
    }
    TEST_ASSERT_EQUAL_UINT32(400, have);
    mf_xfer_cancel(&x);
    TEST_ASSERT_EQUAL_INT(0, mf_xfer_next(&x, frame, sizeof(frame)));            /* a cancelled read sends nothing more */

    mf_xfer_start(&x, &st, seg.rec, seg.seq, have, MF_XFER_RANGE_MAX, 100, 2);   /* the first byte not held */
    TEST_ASSERT_EQUAL_UINT8(MF_READ_OK, x.status);
    while ((n = mf_xfer_next(&x, frame, sizeof(frame))) > 0) {
        TEST_ASSERT_EQUAL_INT(0, mf_xfer_parse(frame, (size_t)n, &f));
        TEST_ASSERT_EQUAL_UINT16(2, f.tag);
        TEST_ASSERT_EQUAL_UINT32(have, f.offset);
        memcpy(held + have, f.payload, f.length);
        have += f.length;
    }
    TEST_ASSERT_TRUE(f.flags & MF_XFER_F_SEG_END);
    TEST_ASSERT_TRUE(f.flags & MF_XFER_F_RANGE_END);
    TEST_ASSERT_EQUAL_UINT32(seg.length_bytes, have);
    TEST_ASSERT_EQUAL_MEMORY(want, held, have);
}

static void test_a_damaged_or_short_frame_is_refused(void)
{
    uint8_t frame[MF_XFER_FRAME_MAX];
    mf_xfer_frame_t f;
    mf_xfer_t x;
    int n;

    mf_xfer_start(&x, &st, seg.rec, seg.seq, 0, 100, 64, 5);
    n = mf_xfer_next(&x, frame, sizeof(frame));
    TEST_ASSERT_GREATER_THAN(MF_XFER_OVERHEAD, n);
    TEST_ASSERT_EQUAL_INT(0, mf_xfer_parse(frame, (size_t)n, &f));
    frame[MF_XFER_HEADER + 3] ^= 0x01;                                            /* one flipped payload bit */
    TEST_ASSERT_EQUAL_INT(-EILSEQ, mf_xfer_parse(frame, (size_t)n, &f));
    frame[MF_XFER_HEADER + 3] ^= 0x01;
    frame[0] = 9;                                                                 /* an unknown type */
    TEST_ASSERT_EQUAL_INT(-EBADMSG, mf_xfer_parse(frame, (size_t)n, &f));
    frame[0] = MF_XFER_TYPE_CHUNK;
    TEST_ASSERT_EQUAL_INT(-EBADMSG, mf_xfer_parse(frame, (size_t)n - 1, &f));     /* a length field that lies */
    TEST_ASSERT_EQUAL_INT(-EBADMSG, mf_xfer_parse(frame, 5, &f));
}

static void test_a_frame_that_does_not_fit_the_buffer_is_an_error_not_a_cut(void)
{
    uint8_t small[20];
    mf_xfer_t x;

    mf_xfer_start(&x, &st, seg.rec, seg.seq, 0, 100, 64, 5);
    TEST_ASSERT_LESS_THAN(0, mf_xfer_next(&x, small, sizeof(small)));
}

/* ---------------------------------------------------------------- the messages (shared fixtures) */

static void test_read_segment_and_its_notes_are_the_fixtures_byte_for_byte(void)
{
    mf_cmd_t c;
    const char *cmd = fixture_text("command_read_segment.json");
    char buf[512];
    char want[512];
    mf_cmd_t ack = {.kind = MF_CMD_CONFIRM};
    mf_segref_t ref = {.rec = 1};
    int n;

    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(cmd, (int)strlen(cmd), &c));
    TEST_ASSERT_EQUAL_INT(MF_CMD_READ_SEGMENT, c.kind);
    TEST_ASSERT_EQUAL_UINT32(1, c.read.rec);
    TEST_ASSERT_EQUAL_UINT32(0, c.read.seq);
    TEST_ASSERT_EQUAL_UINT32(1200, c.read.offset);
    TEST_ASSERT_EQUAL_UINT32(65536, c.read.length);
    TEST_ASSERT_EQUAL_UINT16(200, c.read.chunk);
    TEST_ASSERT_EQUAL_UINT16(7, c.read.tag);

    strcpy(want, fixture_text("notification_segment_read.json"));
    n = mf_note_segment_read_json(1, 0, 7, 38000, 1200, 36800, MF_READ_OK, buf, sizeof(buf));
    TEST_ASSERT_GREATER_THAN(0, n);
    TEST_ASSERT_EQUAL_STRING(want, buf);

    strcpy(want, fixture_text("notification_ack.json"));
    ref.seqs[0] = 0;
    ref.seqs[1] = 1;
    ref.seqs[2] = 2;
    ref.nseq = 3;
    n = mf_note_ack_json(ack.kind, &ref, 1, buf, sizeof(buf));
    TEST_ASSERT_GREATER_THAN(0, n);
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

static void test_the_invalid_read_commands_are_refused(void)
{
    const char *names[] = {"invalid/command_read_segment_small_chunk.json", "invalid/command_read_segment_no_tag.json"};
    mf_cmd_t c;

    for (int i = 0; i < 2; i++) {
        const char *t = fixture_text(names[i]);

        TEST_ASSERT_LESS_THAN_MESSAGE(0, mf_cmd_parse(t, (int)strlen(t), &c), names[i]);
    }
}

static void test_the_device_answers_a_read_before_its_frames_and_a_disconnect_ends_it(void)
{
    mf_cmd_t c;
    char json[256], buf[256];
    uint8_t frame[MF_XFER_FRAME_MAX];
    int rc;

    snprintf(json, sizeof(json), "{\"chunk\":100,\"cmd\":\"read_segment\",\"length\":4000,\"offset\":0,\"recording_id\":\"r%u\",\"seq\":%u,\"tag\":4}",
             (unsigned)seg.rec, (unsigned)seg.seq);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(json, (int)strlen(json), &c));
    rc = mf_dev_apply(&dev, &c, 10);
    TEST_ASSERT_EQUAL_INT(0, rc);
    TEST_ASSERT_GREATER_THAN(0, mf_dev_reply_json(&dev, &c, rc, buf, sizeof(buf)));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"status\":\"ok\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"tag\":4"));
    TEST_ASSERT_GREATER_THAN(0, mf_dev_next_frame(&dev, frame, sizeof(frame)));
    mf_dev_disconnect(&dev, 20);
    TEST_ASSERT_EQUAL_INT(0, mf_dev_next_frame(&dev, frame, sizeof(frame)));

    /* a segment that is not there is an answer, not silence */
    snprintf(json, sizeof(json), "{\"chunk\":100,\"cmd\":\"read_segment\",\"length\":4000,\"offset\":0,\"recording_id\":\"r%u\",\"seq\":99,\"tag\":5}",
             (unsigned)seg.rec);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(json, (int)strlen(json), &c));
    rc = mf_dev_apply(&dev, &c, 30);
    TEST_ASSERT_GREATER_THAN(0, mf_dev_reply_json(&dev, &c, rc, buf, sizeof(buf)));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"status\":\"gone\""));
    TEST_ASSERT_EQUAL_INT(0, mf_dev_next_frame(&dev, frame, sizeof(frame)));
}

/* ---------------------------------------------------------------- the final UUIDs */

static void test_the_gatt_uuids_are_the_documented_base_and_match_the_shared_table(void)
{
    char *text = strdup(fixture_text("gatt_uuids.tsv")), *cur = text, *l;
    const unsigned slots[] = {MF_GATT_SLOT_SERVICE, MF_GATT_SLOT_COMMAND, MF_GATT_SLOT_EVENT, MF_GATT_SLOT_DATA};
    int rows = 0;

    while ((l = next_line(&cur))) {
        char name[16], uuid[48], props[48], mine[48];
        unsigned slot;

        if (l[0] == '#' || !l[0]) {
            continue;
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(4, sscanf(l, "%15s %x %47s %47s", name, &slot, uuid, props), l);
        TEST_ASSERT_LESS_THAN(4, rows);
        TEST_ASSERT_EQUAL_UINT(slots[rows], slot);
        snprintf(mine, sizeof(mine), "%08x-%04x-%04x-%04x-%012llx", MF_GATT_UUID_FIELDS(slots[rows]));
        TEST_ASSERT_EQUAL_STRING_MESSAGE(uuid, mine, name);
        rows++;
    }
    free(text);
    TEST_ASSERT_EQUAL_INT(4, rows);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_segment_and_every_read_match_the_shared_table);
    RUN_TEST(test_a_relay_takes_frames_checks_them_and_resumes_after_a_drop);
    RUN_TEST(test_a_damaged_or_short_frame_is_refused);
    RUN_TEST(test_a_frame_that_does_not_fit_the_buffer_is_an_error_not_a_cut);
    RUN_TEST(test_read_segment_and_its_notes_are_the_fixtures_byte_for_byte);
    RUN_TEST(test_the_invalid_read_commands_are_refused);
    RUN_TEST(test_the_device_answers_a_read_before_its_frames_and_a_disconnect_ends_it);
    RUN_TEST(test_the_gatt_uuids_are_the_documented_base_and_match_the_shared_table);
    return UNITY_END();
}
