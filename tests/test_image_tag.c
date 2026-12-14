/* The length tag of the ESP32-S3 images and the flat hash (core/mf_update.h, docs/ota-ble.md "The hash of the running image"). */
#include <string.h>

#include "mf_sha256.h"
#include "mf_update.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

typedef struct {
    const uint8_t *p;
    size_t n;
} mem_t;

static int mem_read(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
    const mem_t *m = ctx;

    if (off > m->n || len > m->n - off) {
        return -1;
    }
    memcpy(buf, m->p + off, len);
    return 0;
}

static void test_tag_layout(void)
{
    TEST_ASSERT_EQUAL(16, sizeof(mf_image_tag_t));
    TEST_ASSERT_EQUAL(MF_IMAGE_TAG_LEN, sizeof(mf_image_tag_t));
}

static void test_tag_valid(void)
{
    TEST_ASSERT_TRUE(mf_image_tag_valid(663708, ~663708u, 8u << 20));
    TEST_ASSERT_TRUE(mf_image_tag_valid(8u << 20, ~(8u << 20), 8u << 20));            /* exactly the flash */
    TEST_ASSERT_FALSE(mf_image_tag_valid(0xFFFFFFFFu, 0xFFFFFFFFu, 8u << 20));        /* unstamped: all ones */
    TEST_ASSERT_FALSE(mf_image_tag_valid(0, 0xFFFFFFFFu, 8u << 20));                  /* no length */
    TEST_ASSERT_FALSE(mf_image_tag_valid(663708, 663708u, 8u << 20));                 /* the inverse is not the inverse */
    TEST_ASSERT_FALSE(mf_image_tag_valid(100, ~100u, 8u << 20));                      /* too small to be an image */
    TEST_ASSERT_FALSE(mf_image_tag_valid((8u << 20) + 1, ~((8u << 20) + 1), 8u << 20)); /* longer than the flash */
}

/* A flat image of 0x20000 + 5000 bytes with a pattern in it: the hash of the first `length` bytes is the SHA-256 of that range, not of the rest of the buffer. */
static void test_flat_hash_is_sha256_of_the_range(void)
{
    static uint8_t img[0x20000 + 5000 + 700];
    uint8_t want[32], got[32];
    mem_t m = { img, sizeof(img) };
    mf_sha256_t sha;
    uint32_t length = 0x20000 + 5000;

    for (size_t i = 0; i < sizeof(img); i++) {
        img[i] = (uint8_t)((i * 131u + (i >> 8) * 7u) & 0xFF);
    }
    mf_sha256_init(&sha);
    mf_sha256_update(&sha, img, length);
    mf_sha256_final(&sha, want);
    TEST_ASSERT_TRUE(mf_update_flat_sha256(mem_read, &m, length, got));
    TEST_ASSERT_EQUAL_MEMORY(want, got, 32);
    /* one byte past the range changes nothing, one byte inside it changes the digest */
    img[length] ^= 0xFF;
    TEST_ASSERT_TRUE(mf_update_flat_sha256(mem_read, &m, length, got));
    TEST_ASSERT_EQUAL_MEMORY(want, got, 32);
    img[length - 1] ^= 0xFF;
    TEST_ASSERT_TRUE(mf_update_flat_sha256(mem_read, &m, length, got));
    TEST_ASSERT_NOT_EQUAL(0, memcmp(want, got, 32));
}

static void test_flat_hash_read_failure(void)
{
    uint8_t img[1000] = { 0 };
    uint8_t got[32];
    mem_t m = { img, sizeof(img) };

    TEST_ASSERT_FALSE(mf_update_flat_sha256(mem_read, &m, 2000, got));      /* the length runs past what the flash gives */
    TEST_ASSERT_TRUE(mf_update_flat_sha256(mem_read, &m, 0, got));          /* the empty range is the hash of nothing */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tag_layout);
    RUN_TEST(test_tag_valid);
    RUN_TEST(test_flat_hash_is_sha256_of_the_range);
    RUN_TEST(test_flat_hash_read_failure);
    return UNITY_END();
}
