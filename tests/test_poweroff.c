/* A power off must not arm the wake while the button is still held, or the device starts again at once. */
#include "mf_poweroff.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_a_held_button_waits_then_a_release_arms_the_press_wake(void)
{
    mf_poweroff_t p;
    uint64_t t = 1000;

    mf_poweroff_start(&p, t);
    for (; t < 4000; t += 10) {                       /* three seconds held: never armed */
        TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, true, t));
    }
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, false, t));            /* released now: still settling */
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, false, t + MF_PO_RELEASE_MS - 1));
    TEST_ASSERT_EQUAL_INT(MF_PO_ARM_ON_PRESS, mf_poweroff_poll(&p, false, t + MF_PO_RELEASE_MS));
}

static void test_a_button_that_is_already_up_arms_after_the_settle_time(void)
{
    mf_poweroff_t p;

    mf_poweroff_start(&p, 5000);
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, false, 5000));
    TEST_ASSERT_EQUAL_INT(MF_PO_ARM_ON_PRESS, mf_poweroff_poll(&p, false, 5000 + MF_PO_RELEASE_MS));
}

static void test_contact_bounce_restarts_the_settle_time(void)
{
    mf_poweroff_t p;
    uint64_t t = 0;

    mf_poweroff_start(&p, t);
    mf_poweroff_poll(&p, false, t);
    t += MF_PO_RELEASE_MS - 10;
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, true, t));             /* a bounce just before the settle time ends */
    t += 5;
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, false, t));
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, false, t + MF_PO_RELEASE_MS - 1));
    TEST_ASSERT_EQUAL_INT(MF_PO_ARM_ON_PRESS, mf_poweroff_poll(&p, false, t + MF_PO_RELEASE_MS));
}

static void test_a_jammed_button_arms_the_release_wake(void)
{
    mf_poweroff_t p;
    uint64_t t = 100;

    mf_poweroff_start(&p, t);
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, true, t + MF_PO_JAMMED_MS - 1));
    TEST_ASSERT_EQUAL_INT(MF_PO_ARM_ON_RELEASE, mf_poweroff_poll(&p, true, t + MF_PO_JAMMED_MS));
}

static void test_a_refused_arm_waits_again_and_keeps_the_jam_clock(void)
{
    mf_poweroff_t p;
    uint64_t t = 0;

    mf_poweroff_start(&p, t);
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, false, t));
    t += MF_PO_RELEASE_MS;
    TEST_ASSERT_EQUAL_INT(MF_PO_ARM_ON_PRESS, mf_poweroff_poll(&p, false, t));
    mf_poweroff_again(&p);                             /* the port found the button down under the lock */
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, true, t + 1));
    TEST_ASSERT_EQUAL_INT(MF_PO_WAIT, mf_poweroff_poll(&p, false, t + 2));
    TEST_ASSERT_EQUAL_INT(MF_PO_ARM_ON_PRESS, mf_poweroff_poll(&p, false, t + 2 + MF_PO_RELEASE_MS));
    TEST_ASSERT_EQUAL_INT(MF_PO_ARM_ON_RELEASE, mf_poweroff_poll(&p, true, MF_PO_JAMMED_MS));   /* the clock runs from the start */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_held_button_waits_then_a_release_arms_the_press_wake);
    RUN_TEST(test_a_button_that_is_already_up_arms_after_the_settle_time);
    RUN_TEST(test_contact_bounce_restarts_the_settle_time);
    RUN_TEST(test_a_jammed_button_arms_the_release_wake);
    RUN_TEST(test_a_refused_arm_waits_again_and_keeps_the_jam_clock);
    return UNITY_END();
}
