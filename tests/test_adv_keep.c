/* Advertising comes back after a disconnect. The stack is modelled as Zephyr's host is with one connection: after the
 * disconnect it still holds the connection object, so a start is refused for lack of memory until `recycled`. */
#include "mf_adv_keep.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

typedef struct {
    bool held;                          /* the stack still holds the old connection */
    bool advertising;
    int starts, refused, stops;
    uint32_t interval;
    bool broken;                        /* every start fails for another reason */
} stack_t;

static mf_adv_result_t st_start(void *ctx, uint32_t ms)
{
    stack_t *s = ctx;

    s->starts++;
    if (s->broken) {
        return MF_ADV_FAILED;
    }
    if (s->held) {
        s->refused++;
        return MF_ADV_BUSY;
    }
    s->advertising = true;
    s->interval = ms;
    return MF_ADV_OK;
}

static void st_stop(void *ctx)
{
    stack_t *s = ctx;

    s->stops++;
    s->advertising = false;
}

static void setup(mf_adv_keep_t *k, stack_t *s)
{
    mf_adv_keep_ops_t ops = {.start = st_start, .stop = st_stop, .ctx = s};

    *s = (stack_t){0};
    mf_adv_keep_init(k, &ops);
}

static void connect(mf_adv_keep_t *k, stack_t *s)
{
    s->advertising = false;             /* the stack ends a connectable advertisement by itself */
    s->held = true;
    mf_adv_keep_connected(k);
}

static void test_advertises_when_asked(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    TEST_ASSERT_EQUAL_INT(0, mf_adv_keep_want(&k, 1000));
    TEST_ASSERT_TRUE(s.advertising);
    TEST_ASSERT_EQUAL_UINT32(1000, s.interval);
    TEST_ASSERT_EQUAL_INT(0, mf_adv_keep_want(&k, 0));
    TEST_ASSERT_FALSE(s.advertising);
}

static void test_recycled_restarts_after_a_disconnect(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    mf_adv_keep_want(&k, 1000);
    connect(&k, &s);
    mf_adv_keep_want(&k, 500);                       /* the core changes its mind while linked: remembered, not started */
    TEST_ASSERT_FALSE(s.advertising);
    TEST_ASSERT_EQUAL_INT(0, s.starts - 1);
    mf_adv_keep_disconnected(&k);                    /* the host has not released the connection yet */
    TEST_ASSERT_FALSE(s.advertising);
    TEST_ASSERT_TRUE(mf_adv_keep_retry_pending(&k)); /* the timer is armed in case the callback never comes */
    s.held = false;
    mf_adv_keep_recycled(&k);
    TEST_ASSERT_TRUE(s.advertising);
    TEST_ASSERT_EQUAL_UINT32(500, s.interval);       /* the latest wish, not the one from before the link */
    TEST_ASSERT_FALSE(mf_adv_keep_retry_pending(&k));
}

static void test_a_start_refused_for_room_is_tried_again(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    mf_adv_keep_want(&k, 1000);
    connect(&k, &s);
    mf_adv_keep_disconnected(&k);
    mf_adv_keep_recycled(&k);                        /* recycled is reported before the stack really has room: refused */
    TEST_ASSERT_FALSE(s.advertising);
    TEST_ASSERT_EQUAL_INT(1, s.refused);
    TEST_ASSERT_TRUE(mf_adv_keep_retry_pending(&k));
    mf_adv_keep_retry(&k);
    TEST_ASSERT_EQUAL_INT(2, s.refused);
    s.held = false;
    mf_adv_keep_retry(&k);
    TEST_ASSERT_TRUE(s.advertising);
    TEST_ASSERT_FALSE(mf_adv_keep_retry_pending(&k));
}

static void test_the_timer_alone_is_enough(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    mf_adv_keep_want(&k, 2000);
    connect(&k, &s);
    mf_adv_keep_disconnected(&k);
    s.held = false;                                  /* the recycled callback is lost */
    mf_adv_keep_retry(&k);
    TEST_ASSERT_TRUE(s.advertising);
    TEST_ASSERT_EQUAL_UINT32(2000, s.interval);
}

static void test_a_new_interval_while_the_stack_is_full_is_not_lost(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    mf_adv_keep_want(&k, 1000);
    connect(&k, &s);
    mf_adv_keep_disconnected(&k);
    TEST_ASSERT_EQUAL_INT(0, mf_adv_keep_want(&k, 250));   /* the core asks again before the recycle: refused, remembered */
    TEST_ASSERT_FALSE(s.advertising);
    TEST_ASSERT_TRUE(mf_adv_keep_retry_pending(&k));
    s.held = false;
    mf_adv_keep_recycled(&k);
    TEST_ASSERT_EQUAL_UINT32(250, s.interval);
}

static void test_off_stays_off_after_a_disconnect(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    mf_adv_keep_want(&k, 1000);
    connect(&k, &s);
    mf_adv_keep_want(&k, 0);
    mf_adv_keep_disconnected(&k);
    TEST_ASSERT_FALSE(mf_adv_keep_retry_pending(&k));
    s.held = false;
    mf_adv_keep_recycled(&k);
    TEST_ASSERT_FALSE(s.advertising);
}

static void test_another_failure_is_reported_and_not_retried(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    s.broken = true;
    TEST_ASSERT_EQUAL_INT(-1, mf_adv_keep_want(&k, 1000));
    TEST_ASSERT_FALSE(mf_adv_keep_retry_pending(&k));
}

static void test_a_second_disconnect_cycle_works(void)
{
    mf_adv_keep_t k;
    stack_t s;

    setup(&k, &s);
    mf_adv_keep_want(&k, 1000);
    for (int i = 0; i < 5; i++) {
        connect(&k, &s);
        mf_adv_keep_disconnected(&k);
        s.held = false;
        mf_adv_keep_recycled(&k);
        TEST_ASSERT_TRUE(s.advertising);
        TEST_ASSERT_TRUE(mf_adv_keep_running(&k));
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_advertises_when_asked);
    RUN_TEST(test_recycled_restarts_after_a_disconnect);
    RUN_TEST(test_a_start_refused_for_room_is_tried_again);
    RUN_TEST(test_the_timer_alone_is_enough);
    RUN_TEST(test_a_new_interval_while_the_stack_is_full_is_not_lost);
    RUN_TEST(test_off_stays_off_after_a_disconnect);
    RUN_TEST(test_another_failure_is_reported_and_not_retried);
    RUN_TEST(test_a_second_disconnect_cycle_works);
    return UNITY_END();
}
