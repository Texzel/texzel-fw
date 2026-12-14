/* the hardware watchdog and its supervisor (core/mf_watchdog.h, app/src/mf_app.c). Included at the end of test_app.c, so it shares the rig of test_update_gate.inc
 * (boot_rig, boot_clean) and run_until. The stand in of the chip (ports/zephyr/sim/mf_sim_wdt.c) says whether the hardware timeout ran out, and what the next start
 * reads as the cause of the reset. */

#include "mf_watchdog.h"

/* The application for `ms` of simulated time with the supervisor thread's look every MF_WD_PERIOD_MS. `loop_alive` false is a hung application loop: the supervisor
 * still looks, nobody polls. Stops early when the hardware watchdog has run out, and returns how many ms it ran. */
static int64_t wd_run(int64_t ms, bool loop_alive)
{
	int64_t start = k_uptime_get(), end = start + ms, next_look = start;

	while (k_uptime_get() < end && !mf_sim_wdt_expired()) {
		if (loop_alive) {
			mf_app_poll(app);
		}
		if (k_uptime_get() >= next_look) {
			mf_app_supervise(app);
			next_look += MF_WD_PERIOD_MS;
		}
		k_msleep(5);
	}
	return k_uptime_get() - start;
}

static void wd_clean(void)
{
	boot_clean();
	mf_sim_wd_audio(false, false);
	mf_sim_wdt_set_cause(MF_RESET_NONE);
	mf_sim_wdt_clear_retained();
}

ZTEST(mf_app, test_29_a_healthy_image_is_fed_for_as_long_as_it_runs_and_the_loop_never_sleeps_past_the_stale_time)
{
	unsigned int feeds;

	wd_clean();
	boot_rig(true);
	zassert_equal(mf_sim_wdt_timeout_ms(), CONFIG_MF_WDT_TIMEOUT_MS, "the application starts the watchdog with the configured timeout");
	feeds = mf_sim_wdt_feeds();
	zassert_true(wd_run(60000, true) >= 60000, "it ran the whole time");
	zassert_false(mf_sim_wdt_expired(), "a minute with a healthy loop: the watchdog never runs out");
	zassert_true(mf_sim_wdt_feeds() >= feeds + 60000 / MF_WD_PERIOD_MS - 2, "it was fed at every look of the supervisor");
	zassert_true(mf_app_next_ms(app) <= 2000u, "the loop sleeps at most to its card check: far below the stale time of the supervisor");
	zassert_false(any_msg_has("boot_reason"), "a start whose cause the chip does not say reports none");
	wd_clean();
}

ZTEST(mf_app, test_32_in_normal_running_a_hang_resets_and_the_boot_reason_is_in_the_capability_record)
{
	wd_clean();
	boot_rig(true);
	wd_run(15000, true);
	zassert_false(mf_sim_wdt_expired());
	wd_run(MF_WD_STALE_MS + CONFIG_MF_WDT_TIMEOUT_MS + 2u * MF_WD_PERIOD_MS, false);
	zassert_true(mf_sim_wdt_expired(), "the hung loop was not fed");

	mf_sim_wdt_reset();
	boot_rig(true);
	zassert_true(any_msg_has("\"boot_reason\":{\"cause\":\"watchdog\",\"count\":1,\"stuck\":[\"app\"]}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_equal(strcmp(mf_app_dev(app)->cap.boot_cause, "watchdog"), 0);

	/* it hangs again: the count of resets in a row goes up */
	wd_run(15000, true);
	wd_run(MF_WD_STALE_MS + CONFIG_MF_WDT_TIMEOUT_MS + 2u * MF_WD_PERIOD_MS, false);
	zassert_true(mf_sim_wdt_expired());
	mf_sim_wdt_reset();
	boot_rig(true);
	zassert_true(any_msg_has("\"boot_reason\":{\"cause\":\"watchdog\",\"count\":2,\"stuck\":[\"app\"]}"), "first %s", nmsgs ? msgs[0] : "-");

	/* a start after a power cut says "power" and the count starts again */
	mf_sim_wdt_set_cause(MF_RESET_POWER);
	boot_rig(true);
	zassert_true(any_msg_has("\"boot_reason\":{\"cause\":\"power\"}"), "first %s", nmsgs ? msgs[0] : "-");
	wd_clean();
}

ZTEST(mf_app, test_33_a_hung_microphone_reader_is_named_and_a_stopped_microphone_is_not_a_hang)
{
	wd_clean();
	boot_rig(true);
	mf_sim_wd_audio(true, false);                                   /* the microphone runs and its reader checks in */
	wd_run(MF_WD_STALE_MS * 2u, true);
	zassert_false(mf_sim_wdt_expired(), "a reader that checks in is fine");
	mf_sim_wd_audio(false, false);                                  /* the microphone stops (a power off): the reader is not expected to run */
	wd_run(MF_WD_STALE_MS * 2u, true);
	zassert_false(mf_sim_wdt_expired(), "and a reader that has nothing to do is not a hang");

	mf_sim_wd_audio(true, true);                                    /* the microphone runs and the reader hangs; the application loop is fine */
	wd_run(MF_WD_STALE_MS + CONFIG_MF_WDT_TIMEOUT_MS + 2u * MF_WD_PERIOD_MS, true);
	zassert_true(mf_sim_wdt_expired(), "only the reader hung and the chip is reset all the same");
	mf_sim_wdt_reset();
	mf_sim_wd_audio(false, false);
	boot_rig(true);
	zassert_true(any_msg_has("\"boot_reason\":{\"cause\":\"watchdog\",\"count\":1,\"stuck\":[\"audio\"]}"), "first %s", nmsgs ? msgs[0] : "-");
	wd_clean();
}

ZTEST(mf_app, test_34_a_cleared_cause_does_not_hide_a_watchdog_reset_and_a_software_reset_is_not_one)
{
	wd_clean();
	boot_rig(true);
	wd_run(15000, true);
	wd_run(MF_WD_STALE_MS + CONFIG_MF_WDT_TIMEOUT_MS + 2u * MF_WD_PERIOD_MS, false);
	zassert_true(mf_sim_wdt_expired());
	mf_sim_wdt_set_cause(MF_RESET_NONE);                            /* a bootloader in front cleared the chip's cause bits */
	boot_rig(true);
	zassert_true(any_msg_has("\"boot_reason\":{\"cause\":\"watchdog\",\"count\":1,\"stuck\":[\"app\"]}"), "the retained record stands in: first %s", nmsgs ? msgs[0] : "-");

	mf_sim_wdt_set_cause(MF_RESET_SOFTWARE);                        /* a reset that was not the watchdog's: the stale record of before must not name a loop */
	boot_rig(true);
	zassert_true(any_msg_has("\"boot_reason\":{\"cause\":\"software\"}"), "first %s", nmsgs ? msgs[0] : "-");
	wd_clean();
}
