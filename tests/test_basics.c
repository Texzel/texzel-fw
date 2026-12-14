/* the host build runs, the shared utilities are right, the fixtures are wired in. */
#include <string.h>

#include "fixture.h"
#include "mf_crc32.h"
#include "mf_hal.h"
#include "mf_sha256.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_crc32_matches_the_ieee_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, mf_crc32(0, "123456789", 9));
    TEST_ASSERT_EQUAL_HEX32(0u, mf_crc32(0, "", 0));
}

static void test_crc32_can_be_chained(void)
{
    uint32_t whole = mf_crc32(0, "123456789", 9);
    uint32_t part = mf_crc32(mf_crc32(0, "1234", 4), "56789", 5);

    TEST_ASSERT_EQUAL_HEX32(whole, part);
}

static void hex_of(const void *data, size_t len, char out[65])
{
    mf_sha256_t s;
    uint8_t d[32];

    mf_sha256_init(&s);
    mf_sha256_update(&s, data, len);
    mf_sha256_final(&s, d);
    mf_sha256_hex(d, out);
}

static void test_sha256_known_vectors(void)
{
    char hex[65];

    hex_of("", 0, hex);
    TEST_ASSERT_EQUAL_STRING("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", hex);
    hex_of("abc", 3, hex);
    TEST_ASSERT_EQUAL_STRING("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", hex);
    hex_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, hex);
    TEST_ASSERT_EQUAL_STRING("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", hex);
}

static void test_sha256_streaming_equals_one_shot(void)
{
    static uint8_t data[1000];
    char one[65], two[65];
    mf_sha256_t s;
    uint8_t d[32];

    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)(i * 7);
    }
    hex_of(data, sizeof(data), one);
    mf_sha256_init(&s);
    for (size_t off = 0; off < sizeof(data); off += 61) {
        size_t n = sizeof(data) - off < 61 ? sizeof(data) - off : 61;
        mf_sha256_update(&s, data + off, n);
    }
    mf_sha256_final(&s, d);
    mf_sha256_hex(d, two);
    TEST_ASSERT_EQUAL_STRING(one, two);
}

static void test_the_shared_fixtures_are_wired_in(void)
{
    const char *cap = fixture_text("capability_dk2.json");

    TEST_ASSERT_NOT_NULL(strstr(cap, "\"priority_classes\":3"));
    TEST_ASSERT_NOT_NULL(strstr(fixture_text("schedule_default.tsv"), "0 - - fast 100"));
}

static void test_the_six_interfaces_exist(void)
{
    mf_hal_t hal;

    memset(&hal, 0, sizeof(hal));
    TEST_ASSERT_EQUAL_UINT(512u, MF_SECTOR);
    TEST_ASSERT_EQUAL_UINT(320u, MF_FRAME_SAMPLES);
    TEST_ASSERT_NULL(hal.storage.read);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc32_matches_the_ieee_check_value);
    RUN_TEST(test_crc32_can_be_chained);
    RUN_TEST(test_sha256_known_vectors);
    RUN_TEST(test_sha256_streaming_equals_one_shot);
    RUN_TEST(test_the_shared_fixtures_are_wired_in);
    RUN_TEST(test_the_six_interfaces_exist);
    return UNITY_END();
}
