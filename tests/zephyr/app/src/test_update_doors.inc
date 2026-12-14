/* the update doors (core/mf_update.h, docs/ota-ble.md). Included at the end of test_app.c, so it shares the rig. */

/* The hash of the image that a signed update_mode approves in these tests (64 hex digits). */
#define TEST_SHA "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"

/* Runs the loop for `ms` of the kernel clock, which is what the recorder's own timers follow. */
static void run_until(int64_t ms)
{
	int64_t end = k_uptime_get() + ms;

	while (k_uptime_get() < end) {
		mf_app_poll(app);
		k_msleep(5);
	}
}

ZTEST(mf_app, test_23_update_mode_is_signed_checked_and_opens_only_what_it_says)
{

	enroll_rig();
	mf_sim_audio_quiet(true);                    /* no speech: a segment that stays open for ten minutes of the clock would be a reason to refuse (the recording one) */
	zassert_false(mf_sim_update_ble_open(), "the Bluetooth door is shut at start");

	/* unsigned, from anyone on the link: nothing opens */
	send_cmd("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("\"cmd\":\"update_mode\"") && any_msg_has("\"reason\":\"none\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_ble_open());
	send_cmd("{\"cmd\":\"update_mode\",\"target\":\"usb\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	run_ms(2000);
	zassert_false(mf_sim_update_usb_open(), "an unsigned command never opens the cable door");

	/* the phone's key may not open a door either */
	{
		char env[700];

		sign_cmd(&phone, 'v', ++ctr_v, 0, 0, "{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}", env, sizeof(env));
		send_cmd(env);
		drain();
		zassert_true(any_msg_has("\"reason\":\"role\""));
		zassert_false(mf_sim_update_ble_open());
	}

	/* the server key, but without the owner's confirmation: not a command */
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\"}");
	drain();
	zassert_false(mf_sim_update_ble_open());

	/* signed: the Bluetooth door opens, is acknowledged, and closes by itself */
	mf_sim_power_set(80, false);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"update_mode\",\"note\":\"ack\",\"target\":\"ble\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_true(mf_sim_update_ble_open());
	zassert_false(mf_sim_update_usb_open(), "a Bluetooth window takes no request on the cable");
	run_until(MF_UPDATE_BLE_WINDOW_MS - 5000);             /* by the clock: one pass of the loop costs more than the 5 ms it sleeps */
	zassert_true(mf_sim_update_ble_open(), "still open just before the end");
	run_until(10000);
	zassert_false(mf_sim_update_ble_open(), "the window closes by itself");

	/* a low cell off the charger is refused, and nothing opens */
	mf_sim_power_set(MF_UPDATE_MIN_BATTERY_PCT - 1, false);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("\"note\":\"refused\"") && any_msg_has("\"reason\":\"battery\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_ble_open());

	/* The cable door needs the cable in. Without it the window stays shut */
	mf_sim_power_set(80, false);
	mf_sim_update_set_cable(false);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"usb\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	run_ms(2000);
	drain();
	zassert_true(any_msg_has("\"reason\":\"no_usb\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_usb_open());

	/* with the cable: the cable door opens and the Bluetooth door stays shut, and the window closes by itself */
	mf_sim_update_set_cable(true);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"usb\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"update_mode\",\"note\":\"ack\",\"target\":\"usb\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_true(mf_sim_update_usb_open());
	zassert_false(mf_sim_update_ble_open(), "a cable window takes no request over Bluetooth");
	run_until(MF_UPDATE_BLE_WINDOW_MS + 10000);
	zassert_false(mf_sim_update_usb_open(), "the window closes by itself");

	mf_sim_audio_quiet(false);
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_24_a_recording_recorder_does_not_open_an_update_door)
{

	enroll_rig();
	mf_sim_power_set(80, false);
	send_signed("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2300\"}");
	run_ms(200);
	drain();
	zassert_true(mf_app_dev(app)->capture.active, "a signed capture is running");
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"usb\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	run_ms(2000);
	drain();
	zassert_true(any_msg_has("\"note\":\"refused\"") && any_msg_has("\"reason\":\"recording\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_usb_open(), "the recording goes on");
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_false(mf_sim_update_ble_open());
	send_signed("{\"cmd\":\"capture\",\"on\":false}");
	run_ms(200);
	mf_sim_ble_disconnect();
}
