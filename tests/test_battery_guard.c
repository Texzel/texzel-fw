/* a low battery powers the device off only after three low readings in a row, never while charging, and a failed reading changes nothing. */
#include "mf_battery_guard.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_one_low_reading_does_not_power_off(void)
{
    mf_battery_guard_t g;

    mf_battery_guard_init(&g);
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, MF_BATT_CRITICAL_MV - 1, false));
}

static void test_the_third_low_reading_in_a_row_powers_off_and_it_stays_true(void)
{
    mf_battery_guard_t g;

    mf_battery_guard_init(&g);
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3390, false));
    TEST_ASSERT_TRUE(mf_battery_guard_feed(&g, 3380, false));
    TEST_ASSERT_TRUE(mf_battery_guard_feed(&g, 3370, false));          /* the counter does not run past its limit and wrap */
    TEST_ASSERT_TRUE(mf_battery_guard_feed(&g, 3360, false));
}

static void test_the_limit_itself_is_not_low(void)
{
    mf_battery_guard_t g;

    mf_battery_guard_init(&g);
    for (int i = 0; i < 10; i++) {
        TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, MF_BATT_CRITICAL_MV, false));
    }
}

static void test_a_good_reading_ends_the_run(void)
{
    mf_battery_guard_t g;

    mf_battery_guard_init(&g);
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3700, false));          /* the load went away for a moment */
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_TRUE(mf_battery_guard_feed(&g, 3400, false));
}

static void test_never_while_charging_and_a_charging_reading_ends_the_run(void)
{
    mf_battery_guard_t g;

    mf_battery_guard_init(&g);
    for (int i = 0; i < 10; i++) {
        TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3000, true));
    }
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, true));           /* the cable went in: the run starts again */
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_TRUE(mf_battery_guard_feed(&g, 3400, false));
}

static void test_a_cable_pulled_out_while_the_run_was_full_still_needs_three_new_readings(void)
{
    mf_battery_guard_t g;

    mf_battery_guard_init(&g);
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, true));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_FALSE(mf_battery_guard_feed(&g, 3400, false));
    TEST_ASSERT_TRUE(mf_battery_guard_feed(&g, 3400, false));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_one_low_reading_does_not_power_off);
    RUN_TEST(test_the_third_low_reading_in_a_row_powers_off_and_it_stays_true);
    RUN_TEST(test_the_limit_itself_is_not_low);
    RUN_TEST(test_a_good_reading_ends_the_run);
    RUN_TEST(test_never_while_charging_and_a_charging_reading_ends_the_run);
    RUN_TEST(test_a_cable_pulled_out_while_the_run_was_full_still_needs_three_new_readings);
    return UNITY_END();
}
