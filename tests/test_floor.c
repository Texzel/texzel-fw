/* The version floor and the update record (core/mf_floor.h), and the capability record that carries them. */
#include <errno.h>
#include <string.h>

#include "mf_floor.h"
#include "mf_proto.h"
#include "unity.h"

extern const mf_capability_t mf_cap_cv1;

void setUp(void) {}
void tearDown(void) {}

static void test_the_record_round_trips_and_a_damaged_one_is_refused(void)
{
    mf_floor_rec_t in = {0}, out;
    uint8_t blob[MF_FLOOR_REC_LEN];

    strcpy(in.version, "4.0.1");
    strcpy(in.floor, "4.0.1");
    TEST_ASSERT_EQUAL_INT(MF_FLOOR_REC_LEN, mf_floor_rec_encode(&in, blob));
    TEST_ASSERT_TRUE(mf_floor_rec_decode(blob, sizeof(blob), &out));
    TEST_ASSERT_EQUAL_STRING("4.0.1", out.version);
    TEST_ASSERT_EQUAL_STRING("4.0.1", out.floor);
    blob[10] ^= 1;                                                          /* one bit of the version */
    TEST_ASSERT_FALSE(mf_floor_rec_decode(blob, sizeof(blob), &out));
    TEST_ASSERT_FALSE(mf_floor_rec_decode(blob, sizeof(blob) - 1, &out));   /* short */
}

static void test_the_floor_only_rises(void)
{
    mf_floor_rec_t r = {0};

    TEST_ASSERT_TRUE(mf_floor_raise(&r, "4.0.1"));                           /* from empty */
    TEST_ASSERT_EQUAL_STRING("4.0.1", r.floor);
    TEST_ASSERT_FALSE(mf_floor_raise(&r, "4.0.0"));                          /* lower: no change */
    TEST_ASSERT_FALSE(mf_floor_raise(&r, "4.0.1"));                          /* equal: no change */
    TEST_ASSERT_EQUAL_STRING("4.0.1", r.floor);
    TEST_ASSERT_TRUE(mf_floor_raise(&r, "4.1.0"));
    TEST_ASSERT_EQUAL_STRING("4.1.0", r.floor);
    TEST_ASSERT_FALSE(mf_floor_raise(&r, "dev"));                            /* not a version */
    TEST_ASSERT_FALSE(mf_floor_raise(&r, "4.2"));
    TEST_ASSERT_EQUAL_STRING("4.1.0", r.floor);
}

static void test_the_report_says_kept_only_when_a_record_exists(void)
{
    mf_floor_rec_t r = {0};
    mf_update_report_t rep;

    mf_floor_report(NULL, "4.0.1", &rep);
    TEST_ASSERT_EQUAL_INT(MF_UPD_NONE, rep.state);
    TEST_ASSERT_EQUAL_STRING("", mf_upd_state_name(rep.state));
    strcpy(r.version, "4.0.0");
    mf_floor_report(&r, "4.0.1", &rep);
    TEST_ASSERT_EQUAL_INT(MF_UPD_KEPT, rep.state);
    TEST_ASSERT_EQUAL_STRING("4.0.1", rep.version);
    TEST_ASSERT_EQUAL_STRING("kept", mf_upd_state_name(rep.state));
}

static void test_the_capability_carries_the_floor_and_the_update_state(void)
{
    mf_capability_t c = mf_cap_cv1;
    static char out[4096];

    strcpy(c.device_id, "x");
    strcpy(c.fw_version, "4.0.1");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NULL(strstr(out, "\"fw_floor\""));
    TEST_ASSERT_NULL(strstr(out, "\"update\""));
    strcpy(c.fw_floor, "4.0.1");
    strcpy(c.update, "kept");
    strcpy(c.update_version, "4.0.1");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"fw_floor\":\"4.0.1\",\"fw_version\":\"4.0.1\""));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"update\":{\"state\":\"kept\",\"version\":\"4.0.1\"}"));
    TEST_ASSERT_NULL(strstr(out, "\"why\""));
}

static void test_the_capability_carries_the_image_hash_when_the_board_has_one(void)
{
    mf_capability_t c = mf_cap_cv1;
    static char out[4096];

    strcpy(c.device_id, "x");
    strcpy(c.fw_version, "4.0.1");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NULL(strstr(out, "image_sha256"));
    strcpy(c.image_sha256, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"fw_version\":\"4.0.1\",\"image_sha256\":\"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f\",\"mic\""));
}

static void test_the_capability_carries_the_profile_and_the_live_cluster_values(void)
{
    mf_capability_t c = mf_cap_cv1;
    static char out[4096];

    strcpy(c.device_id, "x");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NULL(strstr(out, "\"profile\""));                      /* no profile: an old record, byte for byte */
    TEST_ASSERT_NULL(strstr(out, "\"clusters\""));
    strcpy(c.profile, "omi/cv1");
    strcpy(c.profile_hash, "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff");
    c.runtime_rev = 2;
    c.free_app = 1234;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"clusters\":{\"runtime\":{\"free_app\":1234,\"rev\":2}},\"device_id\""));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"profile\":\"omi/cv1\",\"profile_hash\":\"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\",\"protocol\":1"));
    c.camera_present = true;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"clusters\":{\"camera\":{\"on\":false},\"runtime\""));
    c.profile_hash[0] = '\0';                                          /* a build with no profile file: the id only */
    TEST_ASSERT_GREATER_THAN_INT(0, mf_capability_json(&c, out, sizeof(out)));
    TEST_ASSERT_NULL(strstr(out, "profile_hash"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_record_round_trips_and_a_damaged_one_is_refused);
    RUN_TEST(test_the_floor_only_rises);
    RUN_TEST(test_the_report_says_kept_only_when_a_record_exists);
    RUN_TEST(test_the_capability_carries_the_floor_and_the_update_state);
    RUN_TEST(test_the_capability_carries_the_image_hash_when_the_board_has_one);
    RUN_TEST(test_the_capability_carries_the_profile_and_the_live_cluster_values);
    return UNITY_END();
}
