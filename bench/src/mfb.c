/*
 * The benchmark image: a standalone firmware that measures what the shared, configurable settings depend on, and prints one
 * results file (docs/diagnostics.md) over the serial console and, when a central asks, over Bluetooth. It needs no account, server or
 * app, keeps no audio and sends none: the microphone is reduced to a few numbers on the chip.
 *
 * Phases, in order (durations scale with CONFIG_MFB_SCALE_PERCENT, 100 is 15 to 30 minutes with the Bluetooth wait):
 *   quiet  the room's noise floor             tone  the reference tone played from a phone (a page or any 1 kHz tone)
 *   opus   encode time per frame, CPU load    card  write and sync latency, worst stall (a scratch window at the END of the card)
 *   wake   sleep wake latency                 idle, adv, rec  the battery per phase (mic off, radio off / advertising / mic and encoder)
 *   conn, ble  connect, MTU, interval, throughput and retries, when a central connects
 *   lost samples (DMA or PDM overruns and gaps, counted by the port from the continuity of the 20 ms blocks) over every time the microphone ran
 *   clock drift is measured throughout from the phone's time lines (T <epoch_ms>) the page sends.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/console/console.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>

#include "mf_diag.h"
#include "mf_store.h"
#include "mf_zephyr.h"
#include "mfb_audio.h"
#include "mfb_metrics.h"

#ifdef CONFIG_BT
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>

#include "mf_diag_gatt.h"
#endif
#ifdef CONFIG_MF_SIM
#include "mf_sim_host.h"
#endif

extern const mf_capability_t *mf_app_model(void);

#define SCALE CONFIG_MFB_SCALE_PERCENT
#define SCALED(ms) ((uint32_t)((uint64_t)(ms) * SCALE / 100u))
#define SAY(...) printk("# " __VA_ARGS__)
#define REPORT_MAX 14336u
#define SCRATCH_SECTORS 8192u              /* 4 MB at the end of the card */
#define BLOCK_SECTORS 8u                   /* one write is 4 KB */

/* ---------------------------------------------------------------- the clock for durations */

/* Time of code that runs: the hardware cycle counter on a board, the host's clock in the simulator (its own clock stands still while code
 * runs). Time of sleeping: always the kernel's. */
#ifdef CONFIG_MF_SIM
static uint32_t cpu_stamp(void) { return mf_host_now_us(); }
static uint32_t cpu_us_since(uint32_t s) { return mf_host_now_us() - s; }
#else
static uint32_t cpu_stamp(void) { return k_cycle_get_32(); }
static uint32_t cpu_us_since(uint32_t s) { return k_cyc_to_us_near32(k_cycle_get_32() - s); }
#endif

static int64_t uptime_us(void)
{
	return k_ticks_to_us_near64(k_uptime_ticks());
}

/* ---------------------------------------------------------------- the report: records go to a buffer, and are printed at the end and on request */

static char report[REPORT_MAX];
static size_t rlen;
static mf_diag_out_t rout;
static uint32_t n_phases, n_skipped;
static bool report_full;

static void to_report(void *ctx, const char *s, size_t n)
{
	ARG_UNUSED(ctx);
	if (rlen + n > sizeof(report)) {
		report_full = true;
		return;
	}
	memcpy(report + rlen, s, n);
	rlen += n;
}

static void to_console(void *ctx, const char *s, size_t n)
{
	ARG_UNUSED(ctx);
#ifdef CONFIG_MF_SIM
	mf_host_stdout(s, n);                   /* the simulated console breaks a line at its buffer size, a UART does not */
#else
	printk("%.*s", (int)n, s);
#endif
}

/* Prints the whole dump again (BEGIN, the records as kept, END). The CRC and the line count were kept as the records were written. */
static void dump(void (*put)(void *, const char *, size_t))
{
	mf_diag_out_t t;

	mf_diag_out_init(&t, put, NULL);
	mf_diag_begin(&t);
	put(NULL, report, rlen);
	t.crc = rout.crc;
	t.lines = rout.lines;
	mf_diag_end(&t);
}

static void metric(mfb_m_t m, int64_t milli, uint32_t n)
{
	mf_diag_metric(&rout, mfb_metrics[m].name, mfb_metrics[m].unit, milli, n);
}

static void stat(mfb_m_t m, uint32_t *v, uint32_t n)
{
	mf_stat_t s;

	mf_stat_calc(v, n, &s);
	mf_diag_stat(&rout, mfb_metrics[m].name, mfb_metrics[m].unit, &s);
}

static void skip(mfb_m_t m, const char *why)
{
	mf_diag_skip(&rout, mfb_metrics[m].name, why);
	n_skipped++;
}

/* ---------------------------------------------------------------- state */

static mf_hal_t hal;
static const mf_capability_t *cap;
static int64_t t_start_ms;
static int64_t drift_first_dev, drift_first_ph, drift_last_dev, drift_last_ph;
static uint32_t drift_pairs;
static volatile bool dump_requested;
static struct {
	bool central_seen;             /* a central reported what it measured */
	int32_t connect_ms;
} link;

static uint32_t noise_rms_x1000;   /* the room's level, for spotting the tone */
static int32_t noise_dbfs_milli;

/* Battery, and the INA219 when the board has one (an alias bench-ina on a ti,ina219 node): a mean current in microamps per phase. */
struct ph {
	const char *name;
	int64_t t0;
	int mv0, pct0;
};
static int64_t ina_sum_ua;
static uint32_t ina_n;

#if DT_NODE_EXISTS(DT_ALIAS(bench_ina))
#include <zephyr/drivers/sensor.h>
static const struct device *const ina = DEVICE_DT_GET(DT_ALIAS(bench_ina));

static void ina_sample(void)
{
	struct sensor_value v;

	if (device_is_ready(ina) && sensor_sample_fetch(ina) == 0 && sensor_channel_get(ina, SENSOR_CHAN_CURRENT, &v) == 0) {
		ina_sum_ua += (int64_t)v.val1 * 1000000 + v.val2;
		ina_n++;
	}
}
#else
static void ina_sample(void)
{
}
#endif

static void ph_begin(struct ph *p, const char *name)
{
	p->name = name;
	p->t0 = k_uptime_get();
	p->mv0 = mf_port_battery_mv();
	p->pct0 = hal.power.battery_pct(hal.power.ctx);
	ina_sum_ua = 0;
	ina_n = 0;
	SAY("phase %s\n", name);
}

static void ph_end(const struct ph *p)
{
	int32_t ua = ina_n ? (int32_t)(ina_sum_ua / ina_n) : -1;

	mf_diag_phase(&rout, p->name, (uint32_t)(k_uptime_get() - p->t0), p->mv0, mf_port_battery_mv(), p->pct0,
		      hal.power.battery_pct(hal.power.ctx), ua);
	n_phases++;
}

/* Sleeps `ms`, a second at a time, sampling the current meter and telling the tester where the run is. */
static void wait_ms(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 1000) {
		k_sleep(K_MSEC(MIN(1000u, ms - t)));
		ina_sample();
		if (t % 30000u == 29000u) {
			SAY("%u of %u s\n", (t + 1000u) / 1000u, ms / 1000u);
		}
	}
}

/* Calls fn for every microphone frame for `ms`, waking on the audio blocks. fn returns true to stop early. */
static void frames_for(uint32_t ms, bool (*fn)(const int16_t *pcm, void *ctx), void *ctx)
{
	int16_t pcm[MF_FRAME_SAMPLES];
	int64_t end = k_uptime_get() + ms;
	int64_t left;

	while ((left = end - k_uptime_get()) > 0) {
		(void)mf_port_wait((uint32_t)MIN(left, 200));
		while (hal.audio.read_frame(hal.audio.ctx, pcm) > 0) {
			if (fn(pcm, ctx)) {
				return;
			}
		}
		ina_sample();
	}
}

/* ---------------------------------------------------------------- control lines (the console and the Bluetooth control characteristic) */

static __maybe_unused void control(const char *line, void *ctx)
{
	char *end;
	long long a;

	ARG_UNUSED(ctx);
	a = strtoll(line + 1, &end, 10);
	if (line[0] == 'T' && end != line + 1) {
		int64_t dev = uptime_us();

		if (drift_pairs++ == 0) {
			drift_first_dev = dev;
			drift_first_ph = a * 1000;
		}
		drift_last_dev = dev;
		drift_last_ph = a * 1000;
	} else if (line[0] == 'C' && end != line + 1) {
		link.connect_ms = (int32_t)a;                   /* the bytes and time the central counted follow; the device counts its own */
		link.central_seen = true;
	} else if (line[0] == 'R') {
		dump_requested = true;
	}
}

#ifndef CONFIG_MF_SIM
static void console_loop(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	console_getline_init();
	for (;;) {
		char *line = console_getline();

		if (line && line[0]) {
			control(line, NULL);
		}
	}
}

K_THREAD_STACK_DEFINE(console_stack, 1536);
static struct k_thread console_thread;
#endif

/* ---------------------------------------------------------------- the phases */

static struct {
	uint32_t n, peak_frames;
	double sumsq, sum;
	int16_t lvl[1500];                    /* per frame level in centi dB, for the 95th percentile */
} q;

static bool quiet_frame(const int16_t *pcm, void *ctx)
{
	mfb_frame_t f;

	ARG_UNUSED(ctx);
	mfb_analyze(pcm, &f);
	if (q.n < ARRAY_SIZE(q.lvl)) {
		q.lvl[q.n] = (int16_t)(mfb_dbfs_milli(f.rms) / 10);
	}
	q.sumsq += (double)f.rms * (double)f.rms;
	q.sum += (double)f.mean;
	q.n++;
	return false;
}

static void phase_quiet(void)
{
	struct ph p;
	int64_t t_on = k_uptime_get();
	int16_t pcm[MF_FRAME_SAMPLES];
	uint32_t waited = 0;

	ph_begin(&p, "quiet");
	SAY("keep the room quiet for %u seconds\n", SCALED(30000) / 1000u);
	(void)hal.audio.power(hal.audio.ctx, true);
	while (hal.audio.read_frame(hal.audio.ctx, pcm) <= 0 && waited < 5000) {          /* the microphone's start up, until its first valid block */
		(void)mf_port_wait(20);
		waited = (uint32_t)(k_uptime_get() - t_on);
	}
	metric(M_BOOT_MIC_MS, (int64_t)(k_uptime_get() - t_on) * 1000, 1);
	frames_for(SCALED(30000), quiet_frame, NULL);
	if (q.n == 0) {
		skip(M_NOISE_DBFS, "the microphone delivered no frames");
		skip(M_NOISE_P95_DBFS, "the microphone delivered no frames");
		skip(M_DC_LSB, "the microphone delivered no frames");
	} else {
		uint32_t k = MIN(q.n, (uint32_t)ARRAY_SIZE(q.lvl)), p95;
		static uint32_t sorted[1500];
		mf_stat_t s;
		float rms = (float)__builtin_sqrt(q.sumsq / q.n);

		for (uint32_t i = 0; i < k; i++) {
			sorted[i] = (uint32_t)(q.lvl[i] + 20000);          /* centi dB shifted to be positive for the sort */
		}
		mf_stat_calc(sorted, k, &s);
		p95 = s.p95;
		noise_rms_x1000 = (uint32_t)(rms * 1000.0f);
		noise_dbfs_milli = mfb_dbfs_milli(rms);
		metric(M_NOISE_DBFS, noise_dbfs_milli, q.n);
		metric(M_NOISE_P95_DBFS, ((int64_t)p95 - 20000) * 10, k);
		metric(M_DC_LSB, (int64_t)(q.sum / q.n * 1000.0), q.n);
	}
	ph_end(&p);
}

static struct {
	uint32_t run, got, clipped;
	float tone_pow;
	int32_t peak;
	float noise;
} tn;

static bool tone_frame(const int16_t *pcm, void *ctx)
{
	mfb_frame_t f;

	ARG_UNUSED(ctx);
	mfb_analyze(pcm, &f);
	if (!mfb_tone_present(&f, tn.noise)) {
		tn.run = 0;
		tn.got = 0;
		tn.tone_pow = 0;
		tn.peak = 0;
		tn.clipped = 0;
		return false;
	}
	if (++tn.run <= 50) {                                       /* a second for the phone's output and the microphone to settle */
		return false;
	}
	tn.tone_pow += f.tone_rms * f.tone_rms;
	tn.peak = MAX(tn.peak, f.peak);
	tn.clipped += f.peak >= 32000;
	return ++tn.got >= 150;                                     /* three seconds of tone is enough */
}

static void phase_tone(void)
{
	struct ph p;
	uint32_t t_wait = SCALED(120000);

	ph_begin(&p, "tone");
	tn.noise = (float)noise_rms_x1000 / 1000.0f;
	SAY("NEED tone\n");
	SAY("play a 1 kHz tone from a phone next to the board (the page does it), about 30 cm away, for 10 seconds\n");
#ifdef CONFIG_MF_SIM
	mf_sim_audio_tone(true);
#endif
	for (uint32_t t = 0; t < t_wait && tn.got < 150; t += 2000) {
		hal.ind.pulse(hal.ind.ctx, MF_PULSE_SHORT);
		frames_for(MIN(2000u, t_wait - t), tone_frame, NULL);
	}
#ifdef CONFIG_MF_SIM
	mf_sim_audio_tone(false);
#endif
	if (tn.got >= 100) {
		int32_t tone_db = mfb_dbfs_milli(__builtin_sqrtf(tn.tone_pow / tn.got));

		metric(M_TONE_DBFS, tone_db, tn.got);
		metric(M_SNR_DB, (int64_t)tone_db - noise_dbfs_milli, tn.got);
		metric(M_TONE_PEAK, (int64_t)tn.peak * 1000, tn.got);
		metric(M_CLIPPED_FRAMES, (int64_t)tn.clipped * 1000, tn.got);
	} else {
		skip(M_TONE_DBFS, "the reference tone was not heard");
		skip(M_SNR_DB, "the reference tone was not heard");
		skip(M_TONE_PEAK, "the reference tone was not heard");
		skip(M_CLIPPED_FRAMES, "the reference tone was not heard");
	}
	ph_end(&p);
}

static uint32_t enc_us[500];

static void phase_opus(void)
{
	struct ph p;
	uint32_t n = MAX(50u, MIN(500u, 500u * SCALE / 100u)), bytes = 0;
	uint64_t total_us = 0;
	uint8_t out[400];
	int16_t pcm[MF_FRAME_SAMPLES];

	ph_begin(&p, "opus");
	for (uint32_t i = 0; i < n; i++) {
		uint32_t s;
		int len;

		mfb_synth_frame(i, pcm);                              /* made outside the timed part */
		s = cpu_stamp();
		len = mf_port_encode(NULL, pcm, out, sizeof(out));
		enc_us[i] = cpu_us_since(s);
		total_us += enc_us[i];
		bytes += len > 0 ? (uint32_t)len + MF_PACKET_HEADER : 0u;
	}
	metric(M_OPUS_CPU_PCT, (int64_t)(total_us * 100000u / ((uint64_t)n * 20000u)), n);
	metric(M_OPUS_BYTES_PER_S, (int64_t)((uint64_t)bytes * 1000u * 1000u / ((uint64_t)n * 20u)), n);
	stat(M_OPUS_ENCODE_US, enc_us, n);
	ph_end(&p);
}

static uint32_t wr_us[512], sy_ms[40];

static void phase_card(uint32_t init_ms)
{
	struct ph p;
	uint64_t sectors = hal.storage.sector_count(hal.storage.ctx);
	uint32_t blocks = MAX(32u, MIN(512u, 512u * SCALE / 100u)), nsync = 0, worst = 0;
	uint8_t buf[BLOCK_SECTORS * MF_SECTOR];
	uint64_t base, total_us = 0;
	uint32_t seed = 0x1234567u, mism = 0;

	ph_begin(&p, "card");
	metric(M_CARD_INIT_MS, (int64_t)init_ms * 1000, 1);
	metric(M_CARD_SIZE_MB, (int64_t)(sectors / 2048u) * 1000, 1);
	if (sectors < 2u * SCRATCH_SECTORS) {
		skip(M_CARD_WRITE_US, "the card is too small for a scratch window");
		skip(M_CARD_SYNC_MS, "the card is too small for a scratch window");
		skip(M_CARD_WRITE_KBPS, "the card is too small for a scratch window");
		skip(M_CARD_WORST_STALL_MS, "the card is too small for a scratch window");
		ph_end(&p);
		return;
	}
	base = sectors - SCRATCH_SECTORS;                      /* never the start of the card, where a Texzel ring has its header */
	for (uint32_t b = 0; b < blocks; b++) {
		uint32_t s;

		for (size_t i = 0; i < sizeof(buf); i += 4) {
			seed = seed * 1664525u + 1013904223u;
			memcpy(buf + i, &seed, 4);
		}
		s = cpu_stamp();
		(void)hal.storage.write(hal.storage.ctx, base + (uint64_t)b * BLOCK_SECTORS, buf, BLOCK_SECTORS);
		wr_us[b] = cpu_us_since(s);
		total_us += wr_us[b];
		worst = MAX(worst, wr_us[b] / 1000u);
		if ((b + 1u) % 16u == 0 && nsync < ARRAY_SIZE(sy_ms)) {   /* the application syncs about once a second, 16 blocks is a burst */
			s = cpu_stamp();
			(void)hal.storage.sync(hal.storage.ctx);
			sy_ms[nsync] = cpu_us_since(s) / 1000u;
			total_us += (uint64_t)sy_ms[nsync] * 1000u;
			worst = MAX(worst, sy_ms[nsync]);
			nsync++;
		}
	}
	/* read the last blocks back: a card that loses writes is a finding */
	seed = 0x1234567u;
	for (uint32_t b = 0; b < blocks; b++) {
		uint8_t back[BLOCK_SECTORS * MF_SECTOR];

		for (size_t i = 0; i < sizeof(buf); i += 4) {
			seed = seed * 1664525u + 1013904223u;
			memcpy(buf + i, &seed, 4);
		}
		if (b + 16u >= blocks) {
			(void)hal.storage.read(hal.storage.ctx, base + (uint64_t)b * BLOCK_SECTORS, back, BLOCK_SECTORS);
			mism += memcmp(back, buf, sizeof(buf)) != 0;
		}
	}
	if (mism) {
		mf_diag_note(&rout, "the card did not return what was written");
	}
	metric(M_CARD_WRITE_KBPS, total_us ? (int64_t)((uint64_t)blocks * sizeof(buf) * 1000u * 1000u / total_us) : 0, blocks);
	metric(M_CARD_WORST_STALL_MS, (int64_t)worst * 1000, blocks);
	stat(M_CARD_WRITE_US, wr_us, blocks);
	stat(M_CARD_SYNC_MS, sy_ms, nsync);
	ph_end(&p);
}

static uint32_t lat[200];

static void phase_wake(void)
{
	struct ph p;

	ph_begin(&p, "wake");
	for (uint32_t i = 0; i < ARRAY_SIZE(lat); i++) {
		int64_t t0 = uptime_us();
		int64_t d;

		k_sleep(K_MSEC(10));
		d = uptime_us() - t0 - 10000;
		lat[i] = d > 0 ? (uint32_t)d : 0u;
	}
	stat(M_WAKE_LATENCY_US, lat, ARRAY_SIZE(lat));
	ph_end(&p);
}

static void phase_idle(void)
{
	struct ph p;

	(void)hal.audio.power(hal.audio.ctx, false);
	ph_begin(&p, "idle");
	wait_ms(SCALED(120000));
	ph_end(&p);
}

/* ---------------------------------------------------------------- Bluetooth */

#ifdef CONFIG_BT
static struct bt_conn *conn;
static int64_t connected_at;

static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

static void on_connected(struct bt_conn *c, uint8_t err)
{
	if (err == 0 && !conn) {
		conn = bt_conn_ref(c);
		connected_at = k_uptime_get();
	}
}

static void on_disconnected(struct bt_conn *c, uint8_t reason)
{
	ARG_UNUSED(reason);
	if (conn == c) {
		bt_conn_unref(conn);
		conn = NULL;
	}
}

BT_CONN_CB_DEFINE(bench_conn_cb) = {.connected = on_connected, .disconnected = on_disconnected};

static bool radio_ready;

static int radio_start(void)
{
	struct bt_le_adv_param param = BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONN, 160, 240, NULL);   /* 100 to 150 ms */
	int rc = 0;

	if (!radio_ready) {
		rc = bt_enable(NULL);
		radio_ready = rc == 0;
		mf_diag_gatt_set_handler(control, NULL);
	}
	return rc ? rc : bt_le_adv_start(&param, ad, ARRAY_SIZE(ad), NULL, 0);
}

static void radio_stop(void)
{
	(void)bt_le_adv_stop();
}

static void interval_of(struct bt_conn *c, void *data)
{
	struct bt_conn_info info;

	if (bt_conn_get_info(c, &info) == 0) {
		*(uint32_t *)data = info.le.interval * 5u / 4u;     /* 1.25 ms units */
	}
}
#endif

#ifdef CONFIG_BT
static void ble_put(void *ctx, const char *s, size_t n)
{
	ARG_UNUSED(ctx);
	(void)mf_diag_gatt_send(s, n);
}

static void dump_to_ble(void)
{
	dump(ble_put);
}
#endif

static void phase_adv(void)
{
	struct ph p;

	ph_begin(&p, "adv");
#ifdef CONFIG_BT
	if (radio_start() != 0) {
		mf_diag_note(&rout, "the radio would not start: the advertising phase ran without it");
	}
#else
	mf_diag_note(&rout, "no radio in this image: the advertising phase ran without it");
#endif
	wait_ms(SCALED(120000));
#ifdef CONFIG_BT
	radio_stop();
#endif
	ph_end(&p);
}

static void phase_rec(void)
{
	struct ph p;
	uint8_t out[400];
	uint32_t frames = 0;
	int16_t pcm[MF_FRAME_SAMPLES];
	int64_t end;

	(void)hal.audio.power(hal.audio.ctx, true);
	ph_begin(&p, "rec");
	end = k_uptime_get() + SCALED(120000);
	while (k_uptime_get() < end) {
		(void)mf_port_wait(200);
		while (hal.audio.read_frame(hal.audio.ctx, pcm) > 0) {
			(void)mf_port_encode(NULL, pcm, out, sizeof(out));      /* what the recorder does, at the pace it does it */
			frames++;
		}
		ina_sample();
	}
	ph_end(&p);
	(void)hal.audio.power(hal.audio.ctx, false);
	(void)frames;
}

static __maybe_unused void ble_skip_all(const char *why)
{
	skip(M_BLE_CONNECT_MS, why);
	skip(M_BLE_MTU, why);
	skip(M_BLE_INTERVAL_MS, why);
	skip(M_BLE_THROUGHPUT_KBPS, why);
	skip(M_BLE_RETRIES, why);
}

static void phase_ble(void)
{
#if defined(CONFIG_BT)
	struct ph p;
	int64_t end = k_uptime_get() + SCALED(180000);
	uint32_t retries = 0, sent = 0, mtu, interval = 0;
	int64_t t0;

	ph_begin(&p, "ble");
	SAY("NEED central: connect from the page (Bluetooth), up to %u seconds\n", SCALED(180000) / 1000u);
	if (radio_start() != 0) {
		ph_end(&p);
		ble_skip_all("the radio would not start");
		return;
	}
	while (!conn && k_uptime_get() < end) {
		k_sleep(K_MSEC(500));
	}
	if (!conn) {
		radio_stop();
		ph_end(&p);
		ble_skip_all("no central connected");
		return;
	}
	ph_end(&p);
	k_sleep(K_SECONDS(3));                                     /* the central subscribes and negotiates the MTU */
	ph_begin(&p, "conn");
	wait_ms(SCALED(60000));
	ph_end(&p);
	mtu = (uint32_t)mf_diag_gatt_mtu();
	bt_conn_foreach(BT_CONN_TYPE_LE, interval_of, &interval);
	(void)mf_diag_gatt_take_sent();
	t0 = k_uptime_get();
	for (uint32_t counter = 0; k_uptime_get() - t0 < SCALED(10000) && conn; counter++) {
		int rc = mf_diag_gatt_stream(counter, mtu - 3u);

		if (rc == -ENOMEM) {
			retries++;
			k_sleep(K_MSEC(2));
		} else if (rc != 0) {
			break;
		}
	}
	k_sleep(K_MSEC(300));
	sent = mf_diag_gatt_take_sent();
	if (link.central_seen) {
		metric(M_BLE_CONNECT_MS, (int64_t)link.connect_ms * 1000, 1);
	} else {
		skip(M_BLE_CONNECT_MS, "the central did not report its connect time");
	}
	metric(M_BLE_MTU, (int64_t)mtu * 1000, 1);
	metric(M_BLE_INTERVAL_MS, (int64_t)interval * 1000, 1);
	if (sent) {
		metric(M_BLE_THROUGHPUT_KBPS, (int64_t)((uint64_t)sent * (mtu - 3u) * 8u * 1000u / (uint64_t)MAX((int64_t)1, k_uptime_get() - t0 - 300)), sent);
	} else {
		skip(M_BLE_THROUGHPUT_KBPS, "the central did not subscribe to the stream");
	}
	metric(M_BLE_RETRIES, (int64_t)retries * 1000, 1);
#elif defined(CONFIG_MF_SIM)
	/* The simulator has no radio: a model of a link stands in, so every record of a real run exists in the dump (and the header says sim). */
	struct ph p;

	ph_begin(&p, "ble");
	k_sleep(K_SECONDS(2));
	ph_end(&p);
	ph_begin(&p, "conn");
	wait_ms(SCALED(60000));
	ph_end(&p);
	metric(M_BLE_CONNECT_MS, 1800 * 1000, 1);
	metric(M_BLE_MTU, 247 * 1000, 1);
	metric(M_BLE_INTERVAL_MS, 30 * 1000, 1);
	metric(M_BLE_THROUGHPUT_KBPS, 380 * 1000, 3200);
	metric(M_BLE_RETRIES, 14 * 1000, 1);
#else
	ble_skip_all("this image has no radio");
#endif
}

/* ---------------------------------------------------------------- the end: gaps, clock, memory, the dump */

/* Samples lost between the microphone and the application over every time it ran, counted by the port from the continuity of the 20 ms
 * blocks (core/mf_gap.h): DMA or PDM overruns, blocks that never came, blocks the port had to drop. The microphone is off by now. */
static void finish_gaps(void)
{
	mf_audio_gaps_t g;
	const char *why = NULL;

	if (hal.audio.gaps == NULL) {
		why = "this board's audio port does not count lost samples";
	} else {
		hal.audio.gaps(hal.audio.ctx, &g);
		if (g.blocks == 0) {
			why = "the microphone delivered no blocks";
		}
	}
	if (why) {
		skip(M_LOST_SAMPLES, why);
		skip(M_GAP_EVENTS, why);
		skip(M_LONGEST_GAP_SAMPLES, why);
		return;
	}
	metric(M_LOST_SAMPLES, (int64_t)g.lost_samples * 1000, g.blocks);
	metric(M_GAP_EVENTS, (int64_t)g.gaps * 1000, g.blocks);
	metric(M_LONGEST_GAP_SAMPLES, (int64_t)g.longest_gap_samples * 1000, g.blocks);
	if (g.lost_samples) {
		mf_diag_note(&rout, "samples were lost between the microphone and the application: the recorder would have a hole in its audio");
	}
}

static void finish_clock(void)
{
#ifdef CONFIG_MF_SIM
	/* the simulated phone: sends its time at the start and the end, and the simulated device runs 20 ppm fast against it */
	drift_first_dev = 0;
	drift_first_ph = 1700000000000000ll;
	drift_last_dev = uptime_us();
	drift_last_ph = drift_first_ph + drift_last_dev - drift_last_dev / 50000;
	drift_pairs = 2;
#endif
	if (drift_pairs >= 2 && drift_last_ph - drift_first_ph >= (int64_t)SCALED(300000) * 1000) {
		int64_t dph = drift_last_ph - drift_first_ph, ddev = drift_last_dev - drift_first_dev;

		metric(M_CLOCK_DRIFT_PPM, (ddev - dph) * 1000000 / dph * 1000 + ((ddev - dph) * 1000000 % dph) * 1000 / dph, drift_pairs);
		metric(M_CLOCK_SPAN_S, dph / 1000, drift_pairs);
	} else {
		skip(M_CLOCK_DRIFT_PPM, drift_pairs < 2 ? "the phone did not send its time (use the page)" : "the run was too short to measure drift");
		skip(M_CLOCK_SPAN_S, "no phone time");
	}
}

K_THREAD_STACK_DEFINE(stack, CONFIG_MF_STACK_SIZE);
static struct k_thread thread;

static void finish_memory(void)
{
	size_t unused = 0;

	if (k_thread_stack_space_get(&thread, &unused) == 0) {
		metric(M_STACK_USED_B, (int64_t)(K_THREAD_STACK_SIZEOF(stack) - unused) * 1000, 1);
		metric(M_STACK_SIZE_B, (int64_t)K_THREAD_STACK_SIZEOF(stack) * 1000, 1);
	}
#ifdef CONFIG_ARM
	{
		extern char __kernel_ram_start[], __kernel_ram_end[];

		metric(M_RAM_STATIC_KB, (int64_t)((__kernel_ram_end - __kernel_ram_start) * 1000 / 1024), 1);
	}
#elif !defined(CONFIG_ARCH_POSIX)
	mf_diag_skip(&rout, mfb_metrics[M_RAM_STATIC_KB].name, "the linker symbols of this architecture are not wired in yet");
	n_skipped++;
#endif
#ifndef CONFIG_ARCH_POSIX
	metric(M_RAM_TOTAL_KB, (int64_t)CONFIG_SRAM_SIZE * 1000, 1);
#endif
}

static const char *reset_name(void)
{
#ifdef CONFIG_MF_SIM
	return "power";
#else
	uint32_t cause = 0;

	(void)hwinfo_get_reset_cause(&cause);
	(void)hwinfo_clear_reset_cause();
	return (cause & RESET_POR) ? "power" : (cause & RESET_PIN) ? "pin" : (cause & RESET_WATCHDOG) ? "watchdog" :
	       (cause & RESET_SOFTWARE) ? "soft" : (cause & RESET_BROWNOUT) ? "brownout" : "other";
#endif
}

static void run(void *a, void *b, void *c)
{
	uint32_t boot_ms = (uint32_t)(uintptr_t)a, card_init_ms = (uint32_t)(uintptr_t)b;
	char caps[MF_DIAG_LINE / 2];
	mf_diag_hdr_t h = {.mode = "bench", .fw = CONFIG_MFB_FW_VERSION, .encoder = mf_port_encoder_name(), .scale = SCALE,
			   .sim = IS_ENABLED(CONFIG_MF_SIM), .clips = false};

	ARG_UNUSED(c);
	if (mf_diag_caps_json(cap, caps, sizeof(caps)) < 0) {
		strcpy(caps, "{}");
	}
	h.model = cap->model;
	h.board = cap->board;
	h.mcu = IS_ENABLED(CONFIG_MF_SIM) ? "native_sim" : CONFIG_SOC;
	h.reset = reset_name();
	h.caps_json = caps;
	mf_diag_out_init(&rout, to_report, NULL);
	mf_diag_hdr(&rout, &h);
	metric(M_BOOT_MS, (int64_t)boot_ms * 1000, 1);

	SAY("%s benchmark %s on %s. It writes to the END of the card: use a spare card.\n", CONFIG_MF_BRAND_NAME, CONFIG_MFB_FW_VERSION,
	    cap->model);
	t_start_ms = k_uptime_get();
	phase_quiet();
	phase_tone();
	phase_opus();
	phase_card(card_init_ms);
	phase_wake();
	phase_idle();
	phase_adv();
	phase_rec();
	phase_ble();
	finish_gaps();
	finish_clock();
	finish_memory();
	if (report_full) {
		mf_diag_note(&rout, "the report buffer filled up: later records were lost");
	}
	mf_diag_done(&rout, (uint32_t)(k_uptime_get() - t_start_ms), n_phases, n_skipped);
	SAY("done. Save the block below (the page does it).\n");
	dump(to_console);
#ifdef CONFIG_MF_SIM
	return;
#else
	for (;;) {                                                         /* the results stay available: the page asks again with R */
		hal.ind.pulse(hal.ind.ctx, MF_PULSE_DOUBLE);
		for (int i = 0; i < 20 && !dump_requested; i++) {
			k_sleep(K_MSEC(500));
		}
		if (dump_requested) {
			dump_requested = false;
			dump(to_console);
#ifdef CONFIG_BT
			if (conn) {
				dump_to_ble();
			}
#endif
		}
	}
#endif
}

int main(void)
{
	uint32_t boot_ms = (uint32_t)k_uptime_get(), init_ms;
	int64_t t0;

	cap = mf_app_model();
	mf_port_clock_init(&hal.clock);
	mf_port_power_init(&hal.power);
	mf_port_indicators_init(&hal.ind);
	t0 = k_uptime_get();
	if (mf_port_storage_init(&hal.storage) != 0) {
		printk("# no card: the card phase will be skipped\n");
		hal.storage.sector_count = NULL;
	}
	init_ms = (uint32_t)(k_uptime_get() - t0);
	if (mf_port_audio_init(&hal.audio) != 0 || mf_port_encoder_init() != 0) {
		printk("# no microphone or encoder: the benchmark cannot run\n");
		return -ENODEV;
	}
#ifndef CONFIG_MF_SIM
	k_thread_create(&console_thread, console_stack, K_THREAD_STACK_SIZEOF(console_stack), console_loop, NULL, NULL, NULL, 10, 0,
			K_NO_WAIT);
#endif
	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), run, (void *)(uintptr_t)boot_ms, (void *)(uintptr_t)init_ms, NULL,
			CONFIG_MF_THREAD_PRIORITY, 0, K_NO_WAIT);
	k_thread_name_set(&thread, "mfb");
	return 0;
}
