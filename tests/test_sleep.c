/* the card's supply is cut when nothing is open and nothing has touched the card for a while, and any access starts it again from
 * cold. The simulated card models the Clip's switched rail (LDO2): cutting it drops what was not synced, and an access while it is off
 * counts a cold start. The current saved is not measured here: that waits on hardware (boards/respeaker_clip/README.md). */
#include <string.h>

#include "audiogen.h"
#include "mf_rec.h"
#include "mf_store.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

#define PKT 80u
#define IDLE_MS 10000u

static simcard_t card;
static mf_store_t st;
static mf_store_cfg_t cfg = {.memo_bytes = 64 * 1024, .slot_bytes = 16 * 1024};

void setUp(void) {}
void tearDown(void)
{
    sim_free(&card);
}

static void up(bool rail)
{
    sim_init(&card, 40000);
    if (rail) {
        sim_enable_rail(&card);
    }
    mf_store_init(&st, &card.hw, "clip-0001", &cfg);
    mf_store_tick(&st, 0);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_BLANK, mf_store_mount(&st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_format(&st));
}

static int write_seg(uint32_t rec, uint32_t packets)
{
    mf_seg_t g = {.rec = rec, .seq = 0, .klass = MF_CLASS_NORMAL, .start = {.clock_ms = 1700000000000ull, .mono_ms = st.now_ms}};
    uint8_t b[PKT];
    int r = mf_store_begin(&st, 0, &g);

    if (r < 0) {
        return r;
    }
    for (uint32_t i = 0; i < packets; i++) {
        memset(b, (int)(rec + i), sizeof(b));
        if ((r = mf_store_append(&st, 0, b, PKT)) < 0) {
            return r;
        }
    }
    return mf_store_close(&st, 0, NULL, NULL);
}

static void test_a_card_with_nothing_to_do_goes_to_sleep_after_the_idle_time_and_loses_nothing(void)
{
    up(true);
    TEST_ASSERT_EQUAL_INT(0, write_seg(1, 30));
    mf_store_tick(&st, IDLE_MS - 1);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, mf_store_sleep_if_idle(&st, IDLE_MS), "not idle long enough");
    TEST_ASSERT_FALSE(mf_store_asleep(&st));
    mf_store_tick(&st, IDLE_MS);
    TEST_ASSERT_EQUAL_INT(1, mf_store_sleep_if_idle(&st, IDLE_MS));
    TEST_ASSERT_TRUE(mf_store_asleep(&st));
    TEST_ASSERT_FALSE(card.rail_on);
    TEST_ASSERT_EQUAL_UINT32(1, card.power_downs);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, card.lost_at_power_down, "everything is synced before the supply goes");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, mf_store_sleep_if_idle(&st, IDLE_MS), "already asleep: nothing to do");
    TEST_ASSERT_EQUAL_UINT32(1, card.power_downs);
}

static void test_the_next_access_starts_the_card_from_cold_and_the_data_is_intact(void)
{
    mf_seg_t g;
    uint8_t buf[PKT + MF_PACKET_HEADER];

    up(true);
    TEST_ASSERT_EQUAL_INT(0, write_seg(1, 30));
    mf_store_tick(&st, IDLE_MS);
    TEST_ASSERT_EQUAL_INT(1, mf_store_sleep_if_idle(&st, IDLE_MS));
    TEST_ASSERT_EQUAL_UINT32(0, card.cold_starts);
    mf_store_tick(&st, IDLE_MS + 500);
    TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, 1, 0));                 /* reads every byte and checks the hash */
    TEST_ASSERT_EQUAL_UINT32(1, card.cold_starts);
    TEST_ASSERT_EQUAL_UINT32(1, st.wakes);
    TEST_ASSERT_FALSE(mf_store_asleep(&st));
    TEST_ASSERT_EQUAL_INT(0, mf_store_find(&st, 1, 0, &g));
    TEST_ASSERT_EQUAL_INT((int)sizeof(buf), mf_store_read(&st, 1, 0, 0, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_UINT8(1, buf[MF_PACKET_HEADER]);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, card.cold_starts, "awake: no second start");
}

static void test_a_card_with_an_open_segment_never_sleeps(void)
{
    mf_seg_t g = {.rec = 2, .klass = MF_CLASS_NORMAL, .start = {.clock_ms = 1700000000000ull, .mono_ms = 0}};
    uint8_t b[PKT] = {0};

    up(true);
    TEST_ASSERT_EQUAL_INT(0, mf_store_begin(&st, 0, &g));
    TEST_ASSERT_EQUAL_INT(0, mf_store_append(&st, 0, b, PKT));
    mf_store_tick(&st, 10 * IDLE_MS);
    TEST_ASSERT_EQUAL_INT(0, mf_store_sleep_if_idle(&st, IDLE_MS));
    TEST_ASSERT_TRUE(card.rail_on);
    TEST_ASSERT_EQUAL_INT(0, mf_store_close(&st, 0, NULL, NULL));
    mf_store_tick(&st, 20 * IDLE_MS);
    TEST_ASSERT_EQUAL_INT(1, mf_store_sleep_if_idle(&st, IDLE_MS));
}

static void test_a_board_without_a_switched_supply_never_sleeps(void)
{
    up(false);
    mf_store_tick(&st, 10 * IDLE_MS);
    TEST_ASSERT_EQUAL_INT(0, mf_store_sleep_if_idle(&st, IDLE_MS));
    TEST_ASSERT_FALSE(mf_store_asleep(&st));
}

static void test_sleep_and_wake_fifty_times_between_segments_keeps_every_segment(void)
{
    uint64_t t = 0;

    up(true);
    for (uint32_t i = 1; i <= 50; i++) {
        mf_store_tick(&st, t);
        TEST_ASSERT_EQUAL_INT(0, write_seg(i, 10 + i));
        t += IDLE_MS;
        mf_store_tick(&st, t);
        TEST_ASSERT_EQUAL_INT(1, mf_store_sleep_if_idle(&st, IDLE_MS));
        t += 5000;
    }
    TEST_ASSERT_EQUAL_UINT32(50, card.power_downs);
    TEST_ASSERT_EQUAL_UINT32(0, card.lost_at_power_down);
    mf_store_init(&st, &card.hw, "clip-0001", &cfg);                       /* a reboot: the ring is whole */
    mf_store_tick(&st, t);
    TEST_ASSERT_EQUAL_INT(MF_MOUNT_OK, mf_store_mount(&st));
    for (uint32_t i = 1; i <= 50; i++) {
        TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, i, 0));
    }
}

static void test_an_explicit_wake_ahead_of_the_access_takes_the_cold_start_out_of_the_access(void)
{
    up(true);
    mf_store_tick(&st, IDLE_MS);
    TEST_ASSERT_EQUAL_INT(1, mf_store_sleep_if_idle(&st, IDLE_MS));
    TEST_ASSERT_EQUAL_INT(0, mf_store_wake(&st));
    TEST_ASSERT_EQUAL_UINT32(1, card.cold_starts);
    TEST_ASSERT_FALSE(mf_store_asleep(&st));
    TEST_ASSERT_EQUAL_INT(0, write_seg(9, 5));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, card.cold_starts, "the segment's own writes found a running card");
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, mf_store_sleep_if_idle(&st, IDLE_MS), "the wake counts as use: the idle time starts again");
}

/* ---------------------------------------------------------------- with the recorder */

static int enc(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap)
{
    (void)ctx;
    (void)pcm;
    (void)cap;
    memset(out, 7, PKT);
    return (int)PKT;
}

static void test_the_recorder_wakes_the_card_at_the_first_voiced_frame_before_it_opens_a_segment(void)
{
    static uint8_t pre_buf[64 * 1024];
    static mf_dev_t dev;
    static mf_rec_t rec;
    static ag_t ag;
    mf_capability_t cap = mf_cap_dk2;
    mf_indicators_t ind = {0};
    mf_rec_cfg_t rc = {.dev = &dev, .ind = &ind, .encode = enc, .preroll_buf = pre_buf, .preroll_cap = sizeof(pre_buf)};
    ag_seg_t segs[] = {{AG_QUIET, 20, -62, 0}, {AG_QUIET, 20, -62, -26}};
    int16_t pcm[MF_FRAME_SAMPLES];
    uint64_t f = 0, slept_at = 0, woke_at = 0, opened_at = 0;
    bool slept = false;

    up(true);
    strcpy(cap.device_id, "clip-0001");
    mf_dev_init(&dev, &st, &cap, 0);
    mf_rec_init(&rec, &rc);
    TEST_ASSERT_TRUE(ag_init(&ag, segs, 2, 12345));
    while (ag_next(&ag, pcm)) {
        uint64_t now = f * MF_VAD_FRAME_MS;
        uint32_t cold = card.cold_starts;
        uint32_t ev;

        mf_store_tick(&st, now);
        ev = mf_rec_frame(&rec, pcm, false, now);
        if (ev & MF_EV_AMBIENT_STARTED && !opened_at) {
            opened_at = f;
        }
        if (card.cold_starts != cold && !woke_at) {
            woke_at = f;
        }
        if (f % 100 == 99 && mf_store_sleep_if_idle(&st, IDLE_MS) && !slept) {      /* the application's card poll, every 2 s */
            slept = true;
            slept_at = f;
        }
        f++;
    }
    TEST_ASSERT_TRUE_MESSAGE(slept, "the quiet room let the card sleep");
    TEST_ASSERT_LESS_THAN_UINT64_MESSAGE(1000, slept_at, "after the idle time, inside the 20 quiet seconds");
    TEST_ASSERT_TRUE_MESSAGE(woke_at > 0 && opened_at > 0, "speech woke the card and opened a segment");
    TEST_ASSERT_LESS_THAN_UINT64_MESSAGE(opened_at, woke_at, "the card was started before the onset needed it");
    TEST_ASSERT_EQUAL_UINT32(0, card.lost_at_power_down);
    mf_rec_stop(&rec, f * MF_VAD_FRAME_MS);
    ag_free(&ag);
    {
        mf_seg_t all[8];
        int n = mf_store_list(&st, all, 8);

        TEST_ASSERT_GREATER_THAN_INT(0, n);
        for (int i = 0; i < n; i++) {
            TEST_ASSERT_EQUAL_INT(0, mf_store_verify(&st, all[i].rec, all[i].seq));
        }
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_card_with_nothing_to_do_goes_to_sleep_after_the_idle_time_and_loses_nothing);
    RUN_TEST(test_the_next_access_starts_the_card_from_cold_and_the_data_is_intact);
    RUN_TEST(test_a_card_with_an_open_segment_never_sleeps);
    RUN_TEST(test_a_board_without_a_switched_supply_never_sleeps);
    RUN_TEST(test_sleep_and_wake_fifty_times_between_segments_keeps_every_segment);
    RUN_TEST(test_an_explicit_wake_ahead_of_the_access_takes_the_cold_start_out_of_the_access);
    RUN_TEST(test_the_recorder_wakes_the_card_at_the_first_voiced_frame_before_it_opens_a_segment);
    return UNITY_END();
}
