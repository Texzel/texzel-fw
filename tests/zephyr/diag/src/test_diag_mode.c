/*
 * The logging mode on native_sim: off by default, per minute records while the microphone plays speech, audio clips only after an
 * explicit opt in, the log kept across a reboot, and no identifier anywhere in what is exported.
 */
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "mf_app.h"
#include "mf_zephyr.h"

static mf_app_t *app;
static char dump[40960];
static size_t dlen;

static void run_ms(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		mf_app_poll(app);
		k_msleep(5);
	}
}

static void to_dump(void *ctx, const char *s, size_t n)
{
	ARG_UNUSED(ctx);
	zassert_true(dlen + n < sizeof(dump), "the dump fits");
	memcpy(dump + dlen, s, n);
	dlen += n;
	dump[dlen] = '\0';
}

static void take_dump(void)
{
	dlen = 0;
	dump[0] = '\0';
	mf_app_diag_dump(mf_app_diag(app), to_dump, NULL);
}

static int count(const char *needle)
{
	int n = 0;

	for (const char *p = dump; (p = strstr(p, needle)) != NULL; p += strlen(needle)) {
		n++;
	}
	return n;
}

static void *suite_setup(void)
{
	app = mf_app_get();
	(void)settings_subsys_init();
	(void)settings_delete("texzel/rules");
	return NULL;
}

ZTEST_SUITE(mf_diag_mode, NULL, suite_setup, NULL, NULL, NULL);

ZTEST(mf_diag_mode, test_01_it_is_off_until_the_owner_switches_it_on)
{
	zassert_ok(mf_app_init(app, mf_app_model()));
	zassert_ok(mf_store_format(mf_app_store(app)));
	run_ms(70000);
	take_dump();
	zassert_not_null(strstr(dump, "MFDIAG-BEGIN 1\n"));
	zassert_equal(count("\"k\":\"min\""), 0, "nothing is logged while it is off");
	zassert_equal(count("\"k\":\"boot\""), 0);
	zassert_not_null(strstr(dump, "\"mode\":\"log\""));
	zassert_false(mf_app_diag(app)->log.enabled);
}

ZTEST(mf_diag_mode, test_02_the_ring_does_not_see_the_window_at_the_end_of_the_card)
{
	mf_store_stats_t st;
	uint64_t sectors = mf_app_hal(app)->storage.sector_count(mf_app_hal(app)->storage.ctx);

	mf_store_stats(mf_app_store(app), &st);
	zassert_equal(st.total_bytes, (sectors - MF_DIAG_WINDOW_SECTORS) * MF_SECTOR);
}

ZTEST(mf_diag_mode, test_03_minutes_are_logged_while_it_is_on)
{
	zassert_ok(mf_app_init(app, mf_app_model()));
	mf_app_diag_set(mf_app_diag(app), &mf_app_hal(app)->storage, true, false);
	mf_app_events(app);
	run_ms(190000);
	take_dump();
	zassert_true(count("\"k\":\"min\"") >= 3, "three minutes in 190 s, got %d", count("\"k\":\"min\""));
	zassert_true(count("\"k\":\"boot\"") >= 1);
	zassert_not_null(strstr(dump, "\"adv\":\""));
	zassert_equal(count("\"k\":\"clip\""), 0, "no audio without the opt in");
	zassert_equal(count("b64"), 0);
	/* the detector heard speech: some minute has a trigger */
	zassert_true(strstr(dump, "\"trig\":0,") == NULL || count("\"trig\":0,") < count("\"k\":\"min\""), "a trigger was counted");
}

ZTEST(mf_diag_mode, test_04_a_clip_exists_only_after_the_opt_in)
{
	mf_app_diag_t *d = mf_app_diag(app);

	mf_app_diag_set(d, &mf_app_hal(app)->storage, true, true);
	mf_app_shutdown(app);                          /* the recording that was open ends; the next one starts with clips on */
	zassert_ok(mf_app_init(app, mf_app_model()));
	zassert_true(d->log.clips, "the opt in was kept");
	run_ms(20000);
	mf_app_shutdown(app);                          /* a clip is cut once its recording is closed */
	run_ms(5000);
	take_dump();
	zassert_true(count("\"k\":\"clip\"") >= 1, "a clip was cut around a detector start");
	zassert_not_null(strstr(dump, "\"clips\":true"));
	mf_app_diag_set(d, &mf_app_hal(app)->storage, true, false);
	zassert_false(d->log.clips);
	mf_app_diag_control(d, "X");               /* the page's clear */
	run_ms(100);
	take_dump();
	zassert_equal(count("\"k\":\"clip\""), 0, "clearing removes the clips");
	zassert_not_null(strstr(dump, "\"clips\":false"));
}

ZTEST(mf_diag_mode, test_05_the_log_survives_a_reboot)
{
	int before;

	mf_app_diag_set(mf_app_diag(app), &mf_app_hal(app)->storage, true, false);
	run_ms(130000);
	take_dump();
	before = count("\"k\":\"min\"");
	zassert_true(before >= 2);
	mf_app_shutdown(app);
	zassert_ok(mf_app_init(app, mf_app_model()));            /* a reboot: the app starts again on the same card */
	take_dump();
	zassert_true(mf_app_diag(app)->log.enabled, "the choice is kept");
	zassert_equal(count("\"k\":\"min\""), before, "the records are still there");
	zassert_true(count("\"k\":\"boot\"") >= 1, "and this boot is in the log");
}

ZTEST(mf_diag_mode, test_06_the_control_lines_switch_it)
{
	mf_app_diag_t *d = mf_app_diag(app);

	mf_app_diag_control(d, "L0");
	run_ms(20);
	zassert_false(d->log.enabled);
	mf_app_diag_control(d, "L1");
	mf_app_diag_control(d, "K1");
	run_ms(20);
	zassert_true(d->log.enabled);
	mf_app_diag_control(d, "K1");
	run_ms(20);
	zassert_true(d->log.clips);
	mf_app_diag_control(d, "L0");
	run_ms(20);
	zassert_false(d->log.clips, "clips never outlive logging");
}

/* PRIVACY: whatever the log holds, the export names no unit, no address and no relay. */
ZTEST(mf_diag_mode, test_07_nothing_that_identifies_leaves_the_device)
{
	mf_app_diag_set(mf_app_diag(app), &mf_app_hal(app)->storage, true, false);
	mf_sim_ble_connect("AA:BB:CC:DD:EE:77");
	run_ms(2000);
	mf_sim_ble_disconnect();
	run_ms(65000);
	take_dump();
	zassert_not_null(strstr(dump, "\"k\":\"conn\""), "the connection is logged");
	zassert_is_null(strstr(dump, "AA:BB"), "no address");
	zassert_is_null(strstr(dump, "EE:77"));
	zassert_is_null(strstr(dump, "device_id"));
	zassert_is_null(strstr(dump, "dk2-"), "no hardware id");
	zassert_is_null(strstr(dump, "relay"));
}
