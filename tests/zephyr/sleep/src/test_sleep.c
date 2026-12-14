/*
 * On native_sim: the whole application with a card whose supply the firmware can switch (the Clip's LDO2, simulated by
 * CONFIG_MF_SIM_CARD_RAIL). Speech records, the room goes quiet, the recording ends, and ten seconds later the supply is cut. Speech
 * wakes the card ahead of the segment it opens, a relay connecting wakes it too, and nothing on the card is lost. What the card draws
 * with its supply off, and the real start up time of an SD card, wait for hardware (boards/respeaker_clip/README.md).
 */
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "mf_app.h"
#include "mf_zephyr.h"

static mf_app_t *app;

static void run_ms(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		mf_app_poll(app);
		k_msleep(5);
	}
}

static void rail(uint32_t *downs, uint32_t *colds, bool *on)
{
	mf_sim_card_rail_stats(downs, colds, on);
}

static void *suite_setup(void)
{
	app = mf_app_get();
	(void)settings_subsys_init();
	(void)settings_delete("texzel/rules");
	return NULL;
}

ZTEST_SUITE(mf_sleep, NULL, suite_setup, NULL, NULL, NULL);

ZTEST(mf_sleep, test_01_the_card_sleeps_when_the_room_is_quiet_and_wakes_for_speech)
{
	uint32_t downs, colds;
	bool on;
	mf_seg_t segs[8];

	zassert_ok(mf_app_init(app, mf_app_model()));
	mf_sim_ble_connect("AA:BB:CC:DD:EE:01");
	run_ms(20);
	{
		static const char fmt[] = "{\"cmd\":\"format_card\",\"confirmed\":true}";

		mf_sim_ble_write((const uint8_t *)fmt, strlen(fmt));
	}
	run_ms(20);
	mf_sim_ble_disconnect();
	run_ms(20);
	zassert_true(mf_app_store(app)->mounted);

	/* speech: the card is in use */
	mf_app_events(app);
	run_ms(6000);
	zassert_true(mf_app_events(app) & MF_EV_AMBIENT_STARTED, "speech starts a recording");
	rail(&downs, &colds, &on);
	zassert_true(on && downs == 0, "no sleep while a segment is open (downs %u)", downs);

	/* the room goes quiet: the hangover ends the segment (10 s), then the card is idle for 10 s and the next card poll cuts the supply */
	mf_sim_audio_quiet(true);
	run_ms(30000);
	zassert_true(mf_app_events(app) & MF_EV_AMBIENT_STOPPED, "the recording ended");
	rail(&downs, &colds, &on);
	zassert_false(on, "the supply is off");
	zassert_equal(downs, 1);
	zassert_true(mf_store_asleep(mf_app_store(app)));
	zassert_equal(mf_app_store(app)->state, MF_STORE_OK, "going to sleep is not an error");

	/* speech again: the card starts from cold before the segment opens, and recording carries on as if nothing had happened */
	mf_sim_audio_quiet(false);
	run_ms(6000);
	rail(&downs, &colds, &on);
	zassert_true(on, "the supply is back");
	zassert_true(colds >= 1, "the card was started from cold (%u)", colds);
	zassert_false(mf_store_asleep(mf_app_store(app)));
	zassert_true(mf_app_store(app)->wakes >= 1);
	zassert_true(mf_app_events(app) & MF_EV_AMBIENT_STARTED, "the second recording started");

	/* quiet once more, then everything on the card still matches its hashes (reading wakes the card too) */
	mf_sim_audio_quiet(true);
	run_ms(30000);
	rail(&downs, &colds, &on);
	zassert_false(on);
	zassert_equal(downs, 2);
	int n = mf_store_list(mf_app_store(app), segs, 8);

	zassert_true(n >= 2, "two segments, got %d", n);
	for (int i = 0; i < n; i++) {
		zassert_ok(mf_store_verify(mf_app_store(app), segs[i].rec, segs[i].seq), "segment %d matches its hash", i);
	}
	rail(&downs, &colds, &on);
	zassert_true(on, "reading it woke the card");
	zassert_equal(mf_app_store(app)->state, MF_STORE_OK);
}

ZTEST(mf_sleep, test_02_a_relay_connecting_wakes_the_card_and_is_offered_the_segments)
{
	uint32_t downs, colds, colds_before;
	bool on;
	uint8_t buf[MF_PORT_MSG_MAX];
	int messages = 0;
	size_t len;

	mf_sim_audio_quiet(true);
	run_ms(15000);
	rail(&downs, &colds_before, &on);
	zassert_false(on, "asleep before the relay arrives");
	mf_sim_ble_connect("AA:BB:CC:DD:EE:02");
	run_ms(100);
	rail(&downs, &colds, &on);
	zassert_true(on && colds > colds_before, "the connection read the table and woke the card");
	while ((len = mf_sim_ble_take(buf, sizeof(buf) - 1)) > 0) {
		messages++;
	}
	zassert_true(messages >= 2, "the relay got the capability and the status, got %d", messages);
	zassert_equal(mf_app_store(app)->state, MF_STORE_OK);
	mf_sim_ble_disconnect();
}
