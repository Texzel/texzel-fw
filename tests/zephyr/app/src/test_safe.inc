/* safe mode, the crash note, and a start that goes on when the card or the microphone does not start (core/mf_safe.h, app/src/mf_app.c, docs/safe-mode.md). Included at
 * the end of test_app.c after test_watchdog.inc, so it shares the rig of test_update_gate.inc (boot_rig, boot_clean), wd_run and wd_clean, and the signing helpers.
 * The stand in of the chip (ports/zephyr/sim/mf_sim_wdt.c) keeps the crash note in RAM as a board does, says what the next start reads as its cause, and counts the restarts
 * that the application asks for. */

#include "mf_safe.h"

#define HANG_MS (MF_WD_STALE_MS + CONFIG_MF_WDT_TIMEOUT_MS + 2u * MF_WD_PERIOD_MS)

/* The application runs, then its loop hangs, the chip runs out and restarts, and the next start has a relay connected. */
static void crash_once(void)
{
	wd_run(15000, true);
	wd_run(HANG_MS, false);
	zassert_true(mf_sim_wdt_expired(), "the hung loop was not fed");
	mf_sim_wdt_reset();
	boot_rig(true);
}

/* Three crashes in a row: the start after them is safe mode. */
static void to_safe(void)
{
	crash_once();
	zassert_false(any_msg_has("\"mode\":"), "after one crash the start is whole: first %s", nmsgs ? msgs[0] : "-");
	crash_once();
	zassert_false(any_msg_has("\"mode\":"), "after two crashes it is whole too, nothing can be left out");
	crash_once();
	zassert_true(any_msg_has("\"mode\":\"safe\""), "after three crashes it is safe mode: first %s", nmsgs ? msgs[0] : "-");
}

/* The application runs with no relay, as a recorder on its own does, the supervisor looking every 2 s. */
static void quiet_ms(int64_t ms)
{
	int64_t end = k_uptime_get() + ms, next_look = k_uptime_get();

	while (k_uptime_get() < end) {
		mf_app_poll(app);
		if (k_uptime_get() >= next_look) {
			mf_app_supervise(app);
			next_look += MF_WD_PERIOD_MS;
		}
		k_msleep(50);
	}
}

static void safe_clean(void)
{
	mf_sim_audio_fail_init(false);
	mf_sim_audio_fail_power(false);
	mf_sim_storage_fail_init(false);
	mf_sim_button_set(false);
	wd_clean();
	boot_rig(false);                                                 /* the next test finds a whole recorder, on a power up */
}

ZTEST(mf_app, test_41_a_healthy_recorder_says_nothing_about_its_health)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	zassert_false(any_msg_has("health"), "first %s", nmsgs ? msgs[0] : "-");
	safe_clean();
}

ZTEST(mf_app, test_42_three_crashes_in_a_row_start_safe_mode_with_the_radio_up_and_the_card_and_microphone_left_alone)
{
	uint64_t frames;
	unsigned int inits;

	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	crash_once();
	zassert_true(any_msg_has("\"health\":{\"crash_count\":1,\"crash_reason\":\"watchdog\",\"crash_run\":1,\"crash_stage\":\"run\",\"crash_task\":\"app\",\"crash_up_s\":"),
		     "the crash note goes out with the capability record: first %s", nmsgs ? msgs[0] : "-");
	crash_once();
	crash_once();
	zassert_true(any_msg_has("\"crash_count\":3,\"crash_reason\":\"watchdog\",\"crash_run\":3"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_true(any_msg_has("\"mode\":\"safe\""));
	zassert_false(any_msg_has("boot_reason\":{\"cause\":\"software"), "the reset cause is still the watchdog's");

	zassert_false(mf_app_store(app)->mounted, "safe mode never mounts the card");
	zassert_equal(mf_app_mount_result(app), MF_MOUNT_NO_CARD);
	frames = mf_sim_audio_frames();
	run_ms(1500);
	zassert_equal(mf_sim_audio_frames(), frames, "the microphone is not started or read");
	zassert_equal(mf_app_frames(app), 0);
	zassert_false(mf_app_store(app)->mounted, "and the card poll does not mount it either");
	inits = mf_sim_storage_inits();
	zassert_true(inits > 0);

	/* the radio is up and a relay is told: a phone that is not connected finds the recorder advertising */
	mf_sim_ble_disconnect();
	run_ms(300);
	zassert_true(mf_sim_ble_interval_ms() > 0, "Bluetooth advertises in safe mode");
	mf_sim_ble_connect("AA:BB:CC:DD:EE:41");
	run_ms(20);
	drain();
	zassert_true(any_msg_has("\"device_id\""), "a relay that connects gets the capability record");
	safe_clean();
}

ZTEST(mf_app, test_43_safe_mode_keeps_the_same_locks_signed_commands_and_the_pairing_hold)
{
	char env[700];
	uint64_t frames;
	unsigned int doubles;

	wd_clean();
	mf_sim_power_set(100, false);
	enroll_rig();
	to_safe();
	zassert_true(mf_sec_enrolled(mf_app_sec(app)), "the keys and the pairing are read in safe mode");
	zassert_false(mf_app_store(app)->mounted);

	/* plain commands do nothing, as in a normal start */
	send_cmd("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r4300\"}");
	drain();
	zassert_true(any_msg_has("\"note\":\"unsigned\""), "first %s", nmsgs ? msgs[0] : "-");
	send_cmd("{\"cmd\":\"format_card\",\"confirmed\":true}");
	drain();
	zassert_true(any_msg_has("\"cmd\":\"format_card\"") && any_msg_has("\"reason\":\"none\""), "a wipe needs the signature: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_store(app)->mounted);
	send_cmd("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("\"cmd\":\"update_mode\"") && any_msg_has("\"reason\":\"none\""), "an update door needs the signature too: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_ble_open());

	/* a signed command works, and a replay of it does not */
	ctr_s = 0;
	sign_cmd(&srv, 's', ++ctr_s, T0, T0 + 3600, "{\"cmd\":\"set_time\",\"wall_ms\":1790000000000}", env, sizeof(env));
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"clock_ms\":1790000000000"), "the signed set_time took effect, and the status that follows shows the clock: first %s", nmsgs ? msgs[0] : "-");
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"reason\":\"replay\""), "first %s", nmsgs ? msgs[0] : "-");

	/* the signed update door is the way to a good image: it opens, is acknowledged, and closes by itself */
	mf_sim_power_set(80, false);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"update_mode\",\"note\":\"ack\",\"target\":\"ble\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_true(mf_sim_update_ble_open(), "the update door opens in safe mode");
	run_until(MF_UPDATE_BLE_WINDOW_MS + 10000);
	zassert_false(mf_sim_update_ble_open());

	/* even the owner's signed wipe is refused: safe mode never formats the card */
	send_signed("{\"cmd\":\"format_card\",\"confirmed\":true}");
	drain();
	zassert_false(mf_app_store(app)->mounted, "the card is not touched");

	/* and a signed capture finds no microphone: refused, not started */
	frames = mf_sim_audio_frames();
	send_signed("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r4301\"}");
	drain();
	zassert_true(any_msg_has("\"state\":\"refused\"") && any_msg_has("\"reason\":\"busy\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active);
	zassert_equal(mf_sim_audio_frames(), frames);

	/* the owner's hold of 5 seconds still opens the pairing window, with its two short pulses */
	mf_sim_ble_disconnect();
	mf_sim_ble_set_bonded(true);
	run_ms(500);
	doubles = mf_sim_pulses(MF_PULSE_DOUBLE);
	hold_ms(5400);
	zassert_true(mf_sim_ble_window(), "the hold opens the window in safe mode");
	zassert_true(mf_sim_pulses(MF_PULSE_DOUBLE) > doubles);
	run_ms(65000);
	zassert_false(mf_sim_ble_window(), "and it closes again");
	safe_clean();
}

ZTEST(mf_app, test_44_a_power_on_a_wake_a_flat_battery_and_the_reset_pin_start_the_whole_recorder_again)
{
	const mf_reset_t normal[] = {MF_RESET_POWER, MF_RESET_WAKE, MF_RESET_BROWNOUT, MF_RESET_PIN};

	wd_clean();
	mf_sim_power_set(100, false);
	for (unsigned int i = 0; i < ARRAY_SIZE(normal); i++) {
		boot_rig(true);
		to_safe();
		mf_sim_wdt_set_cause(normal[i]);
		boot_rig(true);
		zassert_false(any_msg_has("\"mode\":"), "cause %u: a normal start is whole: first %s", (unsigned int)normal[i], nmsgs ? msgs[0] : "-");
		zassert_false(any_msg_has("\"crash_run\""), "and the count starts again");
		zassert_true(any_msg_has("\"crash_count\":3"), "the note stays in RAM until the power is gone");
		wd_clean();
	}

	/* the power really went: RAM holds anything, and the recorder knows of no crash */
	boot_rig(true);
	to_safe();
	mf_sim_wdt_clear_retained();
	mf_sim_wdt_set_cause(MF_RESET_NONE);
	boot_rig(true);
	zassert_false(any_msg_has("health"), "first %s", nmsgs ? msgs[0] : "-");
	safe_clean();
}

ZTEST(mf_app, test_45_an_update_restart_and_a_plain_restart_are_not_a_crash_and_a_fault_is)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	mf_sim_wdt_set_cause(MF_RESET_SOFTWARE);                         /* the restart that ends an update, or any restart the recorder asked for */
	boot_rig(true);
	zassert_false(any_msg_has("health"), "first %s", nmsgs ? msgs[0] : "-");

	mf_port_crash_fault(0x1234u);                                    /* the fatal error handler of a board: the note, then the restart */
	boot_rig(true);
	zassert_true(any_msg_has("\"crash_count\":1,\"crash_pc\":\"00001234\",\"crash_reason\":\"fault\",\"crash_run\":1,\"crash_stage\":\"run\",\"crash_task\":\"app\""),
		     "first %s", nmsgs ? msgs[0] : "-");

	mf_sim_wdt_set_cause(MF_RESET_SOFTWARE);                         /* then a plain restart: the note is kept, and the count does not go up */
	boot_rig(true);
	zassert_true(any_msg_has("\"crash_count\":1"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(any_msg_has("\"crash_run\":2"));
	safe_clean();
}

ZTEST(mf_app, test_46_a_stall_that_ends_is_not_a_crash_even_if_the_next_reset_is_a_plain_one)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	wd_run(15000, true);
	wd_run(MF_WD_STALE_MS + 3u * MF_WD_PERIOD_MS, false);             /* the supervisor trips and writes the note ... */
	zassert_false(mf_sim_wdt_expired());
	wd_run(10000, true);                                              /* ... and the loop comes back, so the supervisor feeds again and takes the note back */
	mf_sim_wdt_set_cause(MF_RESET_SOFTWARE);
	boot_rig(true);
	zassert_false(any_msg_has("health"), "first %s", nmsgs ? msgs[0] : "-");
	safe_clean();
}

ZTEST(mf_app, test_47_safe_mode_tries_a_full_start_again_a_few_times_and_then_stays_until_a_way_out)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	for (unsigned int round = 1; round <= MF_SAFE_RETRIES; round++) {
		to_safe();
		mf_sim_ble_disconnect();
		run_ms(100);
		quiet_ms(MF_SAFE_RETRY_MS - 60000);
		zassert_equal(mf_sim_restarts(), round - 1, "not before the time: round %u", round);
		quiet_ms(120000);
		zassert_equal(mf_sim_restarts(), round, "after a quiet half hour it restarts to try the whole recorder: round %u", round);
		boot_rig(true);
		zassert_false(any_msg_has("\"mode\":"), "and that start is a whole one: first %s", nmsgs ? msgs[0] : "-");
	}
	to_safe();
	mf_sim_ble_disconnect();
	run_ms(100);
	quiet_ms(3u * MF_SAFE_RETRY_MS);
	zassert_equal(mf_sim_restarts(), MF_SAFE_RETRIES, "the retries are used up: it stays in safe mode and does not restart for ever");
	zassert_true(mf_sim_ble_interval_ms() > 0, "and it is still reachable");

	/* a power on is a way out all the same */
	mf_sim_wdt_set_cause(MF_RESET_POWER);
	boot_rig(true);
	zassert_false(any_msg_has("\"mode\":"));
	safe_clean();
}

ZTEST(mf_app, test_48_a_recorder_that_is_connected_is_not_restarted_for_a_retry)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	to_safe();                                                        /* a relay is connected from now on: an update or a read may be going on */
	quiet_ms(MF_SAFE_RETRY_MS + 120000);
	zassert_equal(mf_sim_restarts(), 0);
	safe_clean();
}

ZTEST(mf_app, test_49_the_owner_holds_the_button_ten_seconds_at_power_on_and_the_recorder_tries_a_whole_start)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	to_safe();
	mf_sim_button_set(true);
	boot_rig(true);                                                   /* the hold is kept through the whole start */
	zassert_equal(mf_sim_restarts(), 1, "the hold clears the count and restarts the chip");
	mf_sim_button_set(false);
	boot_rig(true);
	zassert_false(any_msg_has("\"mode\":"), "the next start is whole: first %s", nmsgs ? msgs[0] : "-");

	/* a button that is held through a start that is already whole does not restart it again and again */
	mf_sim_button_set(true);
	boot_rig(true);
	zassert_equal(mf_sim_restarts(), 1);
	safe_clean();
}

ZTEST(mf_app, test_50_a_microphone_that_does_not_start_does_not_stop_bluetooth_and_the_fault_is_reported)
{
	wd_clean();
	mf_sim_power_set(100, false);
	mf_sim_audio_fail_init(true);
	enroll_rig();
	zassert_true(any_msg_has("\"health\":{\"faults\":\"mic\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(any_msg_has("\"mode\":"));
	zassert_true(mf_app_store(app)->mounted || mf_app_mount_result(app) == MF_MOUNT_BLANK, "the card is used as before");
	mf_sim_ble_disconnect();
	run_ms(300);
	zassert_true(mf_sim_ble_interval_ms() > 0, "the recorder advertises");
	mf_sim_ble_connect("AA:BB:CC:DD:EE:50");
	run_ms(20);
	drain();
	send_signed("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r5000\"}");
	drain();
	zassert_true(any_msg_has("\"state\":\"refused\"") && any_msg_has("\"reason\":\"busy\""), "no sound to record: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active);
	zassert_equal(mf_app_frames(app), 0);
	safe_clean();
}

ZTEST(mf_app, test_51_a_card_that_does_not_start_does_not_stop_bluetooth_and_the_fault_is_reported)
{
	wd_clean();
	mf_sim_power_set(100, false);
	mf_sim_storage_fail_init(true);
	mf_sim_ble_disconnect();
	reboot();
	mf_sim_ble_connect("AA:BB:CC:DD:EE:51");
	run_ms(20);
	drain();
	zassert_true(any_msg_has("\"health\":{\"faults\":\"storage\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_equal(mf_app_mount_result(app), MF_MOUNT_NO_CARD);
	zassert_false(mf_app_store(app)->mounted);
	run_ms(3000);
	zassert_false(mf_app_store(app)->mounted, "the card poll finds no card, and does not crash on the stand in");
	mf_sim_ble_disconnect();
	run_ms(300);
	zassert_true(mf_sim_ble_interval_ms() > 0, "the recorder advertises");

	mf_sim_audio_fail_init(true);                                     /* both at once */
	boot_rig(true);
	zassert_true(any_msg_has("\"health\":{\"faults\":\"mic storage\"}"), "first %s", nmsgs ? msgs[0] : "-");
	safe_clean();
}

ZTEST(mf_app, test_53_the_settings_and_the_keys_are_opened_in_the_keys_step_and_not_in_the_audio_step)
{
	wd_clean();
	boot_rig(false);
	zassert_equal(mf_sim_kv_stage(), MF_STAGE_KEYS, "a hang in the settings would be named as step %s", mf_stage_name(mf_sim_kv_stage()));
	safe_clean();
}

ZTEST(mf_app, test_54_a_microphone_that_does_not_switch_on_is_reported_and_a_capture_is_refused)
{
	wd_clean();
	mf_sim_power_set(100, false);
	mf_sim_audio_fail_power(true);                                    /* the start finds the microphone, and the last step (its supply) fails */
	enroll_rig();
	mf_sim_audio_fail_power(false);
	zassert_true(any_msg_has("\"health\":{\"faults\":\"mic\"}"), "first %s", nmsgs ? msgs[0] : "-");
	send_signed("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r5400\"}");
	drain();
	zassert_true(any_msg_has("\"state\":\"refused\"") && any_msg_has("\"reason\":\"busy\""), "no sound to record: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active);
	safe_clean();
}

static void fault_from_the_work_queue(struct k_work *w)
{
	ARG_UNUSED(w);
	mf_port_crash_fault(0x5678u);
}

K_WORK_DEFINE(fault_work, fault_from_the_work_queue);

/* A crash `run_ms` after the start (a good start, 120 s, comes before it when run_ms is longer). */
static void crash_after(int64_t run_ms)
{
	wd_run(run_ms, true);
	wd_run(HANG_MS, false);
	zassert_true(mf_sim_wdt_expired(), "the hung loop was not fed");
	mf_sim_wdt_reset();
	boot_rig(true);
}

ZTEST(mf_app, test_60_an_image_that_crashes_after_each_good_start_reaches_safe_mode_at_the_tenth_crash_unless_a_long_run_comes_between)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	for (unsigned int i = 1; i < MF_SAFE_STREAK; i++) {
		crash_after(130000);
		zassert_false(any_msg_has("\"mode\":"), "crash %u: every run was a good start, and 3 in a row never comes: first %s", i, nmsgs ? msgs[0] : "-");
	}
	crash_after(130000);
	zassert_true(any_msg_has("\"mode\":\"safe\""), "the tenth crash in a row: first %s", nmsgs ? msgs[0] : "-");
	zassert_true(any_msg_has("\"crash_count\":10"));

	mf_sim_wdt_set_cause(MF_RESET_POWER);                             /* a power on is a way out */
	boot_rig(true);
	zassert_false(any_msg_has("\"mode\":"));
	for (unsigned int i = 1; i < MF_SAFE_STREAK; i++) {
		crash_after(130000);
	}
	wd_run(MF_SAFE_LONG_MS + 60000, true);                            /* then the recorder runs for half an hour: the nine before it are forgotten */
	crash_after(1000);
	crash_after(130000);
	zassert_false(any_msg_has("\"mode\":"), "a long good run ends the streak: first %s", nmsgs ? msgs[0] : "-");
	safe_clean();
}

/* The recorder hangs in `stage` of its start. The supervisor is not running yet, so no note is written, and the bootloader has cleared the cause: what is left is the note of
 * the start itself, with its mark. The next start reads no cause. */
static void hang_at(mf_stage_t stage)
{
	const mf_wdt_t *w = &mf_app_hal(app)->wdt;
	uint8_t *ram = w->retained_crash(w->ctx);
	mf_crash_t r;

	zassert_true(mf_crash_decode(ram, &r), "the note of the start that ran");
	r.stage = stage;
	r.flags = MF_CRASH_F_STARTING;
	mf_crash_encode(&r, ram);
	mf_sim_wdt_set_cause(MF_RESET_NONE);
	boot_rig(true);
}

ZTEST(mf_app, test_61_a_start_that_hangs_before_the_supervisor_runs_is_counted_even_when_the_cause_is_cleared)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	hang_at(MF_STAGE_MOUNT);
	zassert_true(any_msg_has("\"crash_run\":1,\"crash_stage\":\"mount\""), "the hang is a crash, in the step it hung in: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(any_msg_has("\"mode\":"), "one crash is a whole start");
	hang_at(MF_STAGE_MOUNT);
	zassert_true(any_msg_has("\"mode\":\"degraded\""), "first %s", nmsgs ? msgs[0] : "-");
	hang_at(MF_STAGE_MOUNT);
	zassert_true(any_msg_has("\"mode\":\"safe\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_store(app)->mounted, "and safe mode does not touch the card");
	mf_sim_ble_disconnect();
	run_ms(300);
	zassert_true(mf_sim_ble_interval_ms() > 0, "the recorder stays reachable");
	safe_clean();
}

ZTEST(mf_app, test_62_a_flat_battery_in_the_middle_of_a_start_is_not_a_crash)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	mf_sim_power_set(5, false);                                       /* the cell reads 3342 mV at the next start */
	for (int i = 0; i < 4; i++) {
		hang_at(MF_STAGE_MOUNT);
		zassert_false(any_msg_has("health"), "round %d: a low cell may be why the last start stopped: first %s", i, nmsgs ? msgs[0] : "-");
	}
	mf_sim_power_set(100, false);
	safe_clean();
}

ZTEST(mf_app, test_59_a_fault_is_named_for_the_thread_that_ran_it)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(false);                                                  /* the thread that starts the application is the application's */
	mf_port_crash_fault(0x1234u);
	boot_rig(true);
	zassert_true(any_msg_has("\"crash_pc\":\"00001234\"") && any_msg_has("\"crash_task\":\"app\""), "first %s", nmsgs ? msgs[0] : "-");

	wd_clean();
	boot_rig(false);
	k_work_submit(&fault_work);                                       /* a fault in the system work queue is nobody's of ours */
	k_msleep(100);
	boot_rig(true);
	zassert_true(any_msg_has("\"crash_pc\":\"00005678\"") && any_msg_has("\"crash_task\":\"other\""), "first %s", nmsgs ? msgs[0] : "-");
	safe_clean();
}

ZTEST(mf_app, test_55_the_ten_second_hold_lets_its_long_pulse_finish_before_the_restart)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	to_safe();
	mf_sim_button_set(true);
	boot_rig(true);
	mf_sim_button_set(false);
	zassert_equal(mf_sim_restarts(), 1);
	zassert_true(mf_sim_restart_at() - mf_sim_pulse_at(MF_PULSE_LONG) >= 700, "the restart came %lld ms after the long pulse began (the pulse is 600 ms)",
		     (long long)(mf_sim_restart_at() - mf_sim_pulse_at(MF_PULSE_LONG)));
	safe_clean();
}

ZTEST(mf_app, test_56_a_hold_that_reaches_ten_seconds_leaves_the_logging_mode_as_it_was)
{
	bool was;

	wd_clean();
	mf_sim_power_set(100, false);
	mf_sim_button_set(false);
	boot_rig(false);
	was = mf_app_diag(app)->log.enabled;
	mf_sim_button_set(true);                                          /* held through the whole start: past the 2 second switch of the logging mode, to the 10 seconds */
	boot_rig(false);
	mf_sim_button_set(false);
	zassert_equal(mf_app_diag(app)->log.enabled, was, "the hold went through the 2 second switch and left the logging mode switched");
	safe_clean();
}

ZTEST(mf_app, test_57_the_retry_waits_for_half_an_hour_of_quiet_counted_from_the_last_time_a_phone_was_there)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	to_safe();
	quiet_ms(MF_SAFE_RETRY_MS + 60000);                               /* a phone is connected the whole time */
	zassert_equal(mf_sim_restarts(), 0);
	mf_sim_ble_disconnect();
	quiet_ms(60000);
	zassert_equal(mf_sim_restarts(), 0, "the phone has just left: the quiet time starts now");
	quiet_ms(MF_SAFE_RETRY_MS - 120000);
	zassert_equal(mf_sim_restarts(), 0, "not before half an hour of quiet");
	quiet_ms(180000);
	zassert_equal(mf_sim_restarts(), 1, "and then it tries");
	safe_clean();
}

ZTEST(mf_app, test_58_an_open_pairing_window_and_the_enrolment_time_after_it_are_not_quiet)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	to_safe();
	mf_sim_ble_disconnect();
	quiet_ms(MF_SAFE_RETRY_MS - 30000 - 15);
	hold_ms(5400);
	zassert_true(mf_sim_ble_window(), "the window is open");
	quiet_ms(40000);
	zassert_equal(mf_sim_restarts(), 0, "the retry restarted the chip with the pairing window open");
	quiet_ms(MF_SAFE_RETRY_MS);
	zassert_equal(mf_sim_restarts(), 0, "the window closed a minute after the hold, and the keys may follow for three minutes: half an hour of quiet counts from then");
	quiet_ms(200000);
	zassert_equal(mf_sim_restarts(), 1);
	safe_clean();
}

ZTEST(mf_app, test_52_a_stall_that_ends_is_not_read_as_a_watchdog_reset_when_the_chip_gives_no_cause)
{
	wd_clean();
	mf_sim_power_set(100, false);
	boot_rig(true);
	wd_run(15000, true);
	wd_run(MF_WD_STALE_MS + 3u * MF_WD_PERIOD_MS, false);             /* the supervisor trips and names the stuck loop in the watchdog record ... */
	zassert_false(mf_sim_wdt_expired());
	wd_run(10000, true);                                              /* ... the loop comes back, and the supervisor takes the stall back */
	mf_sim_wdt_set_cause(MF_RESET_NONE);                              /* a bootloader that cleared the cause, or an nRF with no cause bit */
	boot_rig(true);
	zassert_false(any_msg_has("\"cause\":\"watchdog\""), "the stall that ended stands in for a watchdog cause: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(any_msg_has("health"), "and it is counted as a crash: first %s", nmsgs ? msgs[0] : "-");
	safe_clean();
}
