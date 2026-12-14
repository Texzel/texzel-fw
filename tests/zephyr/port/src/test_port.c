/* The six interfaces of the Zephyr port on native_sim, one by one, as the core uses them (hal/mf_hal.h). */
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "mf_zephyr.h"

static mf_hal_t hal;

static void *setup(void)
{
	zassert_ok(mf_port_hal_init(&hal));
	return NULL;
}

ZTEST_SUITE(mf_port, NULL, setup, NULL, NULL, NULL);

ZTEST(mf_port, test_clock_is_monotonic_and_follows_sleep)
{
	uint64_t a = hal.clock.mono_ms(hal.clock.ctx);

	k_msleep(100);
	uint64_t b = hal.clock.mono_ms(hal.clock.ctx);

	zassert_true(b >= a + 100 && b < a + 120, "%llu to %llu", a, b);
}

ZTEST(mf_port, test_card_reads_back_what_was_written_and_refuses_outside)
{
	uint8_t w[2 * MF_SECTOR], r[2 * MF_SECTOR];
	uint64_t n = hal.storage.sector_count(hal.storage.ctx);

	zassert_equal(n, 262144);
	for (size_t i = 0; i < sizeof(w); i++) {
		w[i] = (uint8_t)(i * 7 + 1);
	}
	zassert_ok(hal.storage.write(hal.storage.ctx, 100, w, 2));
	zassert_ok(hal.storage.sync(hal.storage.ctx));
	zassert_ok(hal.storage.read(hal.storage.ctx, 100, r, 2));
	zassert_mem_equal(w, r, sizeof(w));
	zassert_ok(hal.storage.write(hal.storage.ctx, n - 1, w, 1), "the last sector is usable");
	zassert_true(hal.storage.write(hal.storage.ctx, n, w, 1) < 0, "past the end fails");
	zassert_true(hal.storage.read(hal.storage.ctx, n - 1, r, 2) < 0);
	zassert_is_null(hal.storage.present, "a board with no detect line says so");
}

ZTEST(mf_port, test_microphone_delivers_one_frame_every_20_ms)
{
	int16_t pcm[MF_FRAME_SAMPLES];
	int got = 0;
	(void)hal.audio.read_frame(hal.audio.ctx, pcm);    /* starts the microphone's clock */
	uint64_t t0 = mf_sim_audio_frames();
	int64_t start = k_uptime_get();

	for (int i = 0; i < 200; i++) {                    /* about a second of 5 ms polls */
		while (hal.audio.read_frame(hal.audio.ctx, pcm) > 0) {
			got++;
		}
		k_msleep(5);
	}
	int expect = (int)((k_uptime_get() - start) / 20);

	zassert_between_inclusive(got, expect - 1, expect + 1, "%d frames in %d ms", got, (int)(k_uptime_get() - start));
	zassert_true(got >= 45);
	zassert_equal(mf_sim_audio_frames() - t0, (uint64_t)got);
	hal.audio.power(hal.audio.ctx, false);
	k_msleep(100);
	zassert_equal(hal.audio.read_frame(hal.audio.ctx, pcm), 0, "no frames while the microphone is off");
	hal.audio.power(hal.audio.ctx, true);
}

ZTEST(mf_port, test_bluetooth_stand_in_follows_the_link)
{
	uint8_t msg[] = "{\"x\":1}", out[32];

	zassert_ok(hal.ble.advertise(hal.ble.ctx, 1000));
	zassert_equal(mf_sim_ble_interval_ms(), 1000);
	zassert_false(hal.ble.connected(hal.ble.ctx));
	zassert_equal(hal.ble.notify(hal.ble.ctx, msg, sizeof(msg) - 1), -ENOTCONN);
	mf_sim_ble_connect("AA");
	zassert_true(hal.ble.connected(hal.ble.ctx));
	zassert_ok(hal.ble.notify(hal.ble.ctx, msg, sizeof(msg) - 1));
	zassert_equal(mf_sim_ble_take(out, sizeof(out)), sizeof(msg) - 1);
	zassert_equal(mf_sim_ble_take(out, sizeof(out)), 0);
	mf_sim_ble_disconnect();
}

ZTEST(mf_port, test_battery_charger_button_and_pulses)
{
	mf_sim_power_set(37, true);
	zassert_equal(hal.power.battery_pct(hal.power.ctx), 37);
	zassert_true(hal.power.charging(hal.power.ctx));
	mf_sim_button_set(true);
	zassert_true(hal.ind.button_down(hal.ind.ctx));
	hal.ind.pulse(hal.ind.ctx, MF_PULSE_LONG);
	zassert_equal(mf_sim_pulses(MF_PULSE_LONG), 1);
	zassert_not_null(hal.ind.motion);
	zassert_false(hal.ind.motion(hal.ind.ctx));
	mf_sim_motion();
	zassert_true(hal.ind.motion(hal.ind.ctx), "one event, once");
	zassert_false(hal.ind.motion(hal.ind.ctx));
}
