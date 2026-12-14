/* the recording rules kept across a reboot (core/mf_settings.h), and the device that restores them through the optional store. */
#include <errno.h>
#include <string.h>

#include "mf_dev.h"
#include "mf_settings.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

void setUp(void) {}
void tearDown(void) {}

static mf_policy_t sample(void)
{
    mf_policy_t p;

    mf_policy_default(&p, 7);
    p.ptt.gesture = MF_MEMO_GESTURE_PTT;
    p.upload.mode = MF_UPLOAD_CHARGING;
    p.upload.burst_minutes = 90;
    p.detector.threshold_db = 14;
    p.detector.hangover_s = 20;
    p.adv.fast_reset_s = 50;
    return p;
}

static void test_a_blob_round_trips_and_refuses_damage(void)
{
    uint8_t blob[MF_SETTINGS_MAX];
    mf_policy_t p = sample(), q;
    int n = mf_settings_encode(&p, blob, sizeof(blob));

    TEST_ASSERT_GREATER_THAN(5, n);
    TEST_ASSERT_EQUAL_INT(0, mf_settings_decode(blob, (size_t)n, &q));
    TEST_ASSERT_EQUAL_UINT32(7, q.version);
    TEST_ASSERT_EQUAL_INT(MF_UPLOAD_CHARGING, q.upload.mode);
    TEST_ASSERT_EQUAL_UINT32(14, q.detector.threshold_db);

    for (int i = 0; i < n; i++) {                                      /* any single flipped bit is refused */
        blob[i] ^= 0x04;
        TEST_ASSERT_LESS_THAN_MESSAGE(0, mf_settings_decode(blob, (size_t)n, &q), "bit flip");
        blob[i] ^= 0x04;
    }
    TEST_ASSERT_EQUAL_INT(-EBADMSG, mf_settings_decode(blob, (size_t)n - 1, &q));   /* truncated */
    TEST_ASSERT_EQUAL_INT(-EBADMSG, mf_settings_decode(blob, 3, &q));
    blob[4] = 2;                                                                    /* a future format */
    TEST_ASSERT_LESS_THAN(0, mf_settings_decode(blob, (size_t)n, &q));
    TEST_ASSERT_EQUAL_INT(-1, mf_settings_encode(&p, blob, 8));                     /* too small a buffer */
}

static uint8_t kv_blob[MF_SETTINGS_MAX];
static int kv_len = -ENOENT;

static int kv_read(void *c, uint8_t *b, size_t cap)
{
    (void)c;
    if (kv_len < 0) {
        return kv_len;
    }
    memcpy(b, kv_blob, (size_t)kv_len < cap ? (size_t)kv_len : cap);
    return kv_len;
}
static int kv_write(void *c, const uint8_t *b, size_t n)
{
    (void)c;
    memcpy(kv_blob, b, n);
    kv_len = (int)n;
    return 0;
}

static void test_the_device_saves_each_policy_and_restores_the_last_one_after_a_reboot(void)
{
    simcard_t card;
    mf_store_t st;
    mf_dev_t dev;
    mf_store_cfg_t cfg = {.memo_bytes = 64 * 1024, .slot_bytes = 16 * 1024};
    mf_kv_t kv = {.read = kv_read, .write = kv_write};
    mf_capability_t cap = mf_cap_dk2;
    mf_cmd_t c = {.kind = MF_CMD_SET_POLICY};

    sim_init(&card, 40000);
    mf_store_init(&st, &card.hw, "dk2-0001", &cfg);
    mf_store_mount(&st);
    mf_store_format(&st);
    strcpy(cap.device_id, "dk2-0001");

    kv_len = -ENOENT;
    mf_dev_init(&dev, &st, &cap, 0);
    mf_dev_set_kv(&dev, &kv);
    TEST_ASSERT_EQUAL_INT(-ENOENT, mf_dev_restore(&dev));               /* never configured: the defaults */
    TEST_ASSERT_EQUAL_UINT32(1, dev.policy.version);

    c.policy = sample();
    TEST_ASSERT_EQUAL_INT(0, mf_dev_apply(&dev, &c, 100));

    mf_dev_init(&dev, &st, &cap, 0);                                   /* the reboot */
    mf_dev_set_kv(&dev, &kv);
    TEST_ASSERT_EQUAL_INT(0, mf_dev_restore(&dev));
    TEST_ASSERT_EQUAL_UINT32(7, dev.policy.version);
    TEST_ASSERT_EQUAL_INT(MF_MEMO_GESTURE_PTT, dev.policy.ptt.gesture);
    TEST_ASSERT_EQUAL_INT(MF_UPLOAD_CHARGING, dev.policy.upload.mode);

    kv_blob[10] ^= 0x01;                                               /* damaged on flash */
    mf_dev_init(&dev, &st, &cap, 0);
    mf_dev_set_kv(&dev, &kv);
    TEST_ASSERT_LESS_THAN(0, mf_dev_restore(&dev));
    TEST_ASSERT_EQUAL_UINT32(1, dev.policy.version);

    mf_dev_set_kv(&dev, NULL);                                         /* a board without a store forgets, as before */
    TEST_ASSERT_EQUAL_INT(-ENOENT, mf_dev_restore(&dev));
    sim_free(&card);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_blob_round_trips_and_refuses_damage);
    RUN_TEST(test_the_device_saves_each_policy_and_restores_the_last_one_after_a_reboot);
    return UNITY_END();
}
