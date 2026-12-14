/*
 * The whole application on native_sim: the core, the Zephyr port with its stand ins (a card in a file, the shared recording of speech as
 * the microphone, Bluetooth in memory) and the relay session, driven by the simulated clock. What it proves is the wiring and the port;
 * the numbers of the detector and the ring are the host suite's, and everything on a board waits for hardware.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <opus.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "mf_adv.h"
#include "mf_app.h"
#include "mf_crc32.h"
#include "mf_settings.h"
#include "mf_update.h"
#include "mf_zephyr.h"

static mf_app_t *app;

/* Runs the application for `ms` of simulated time. */
static void run_ms(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		mf_app_poll(app);
		k_msleep(5);
	}
}

/* Collects every message the device notified, as one string each. */
#define MAXMSG 64
static char msgs[MAXMSG][MF_PORT_MSG_MAX];
static int nmsgs;

static void drain(void)
{
	uint8_t buf[MF_PORT_MSG_MAX];
	size_t n;

	nmsgs = 0;
	while (nmsgs < MAXMSG && (n = mf_sim_ble_take(buf, sizeof(buf) - 1)) > 0) {
		memcpy(msgs[nmsgs], buf, n);
		msgs[nmsgs][n] = '\0';
		nmsgs++;
	}
}

static bool any_msg_has(const char *needle)
{
	for (int i = 0; i < nmsgs; i++) {
		if (strstr(msgs[i], needle)) {
			return true;
		}
	}
	return false;
}

static void send_cmd(const char *json)
{
	mf_sim_ble_write((const uint8_t *)json, strlen(json));
	run_ms(20);
}

static void *suite_setup(void)
{
	app = mf_app_get();
	/* The flash of native_sim can outlive a run (flash.bin): start from the factory state, as a board that was never configured. */
	(void)settings_subsys_init();
	(void)settings_delete("texzel/rules");
	return NULL;
}

ZTEST_SUITE(mf_app, NULL, suite_setup, NULL, NULL, NULL);

/* A card nobody has formatted is reported and left alone until the owner says so (storage rules). */
ZTEST(mf_app, test_01_a_blank_card_waits_for_the_owner)
{
	zassert_ok(mf_app_init(app, mf_app_model()));
	zassert_equal(mf_app_mount_result(app), MF_MOUNT_BLANK);
	run_ms(500);
	zassert_equal(mf_app_frames(app), 0, "nothing is recorded on a card that is not mounted");
	zassert_true(mf_sim_audio_frames() > 10, "the microphone is drained all the same");
}

/* A relay connects, learns what the device is and tells it to format. Every message is JSON text of the shared protocol. */
ZTEST(mf_app, test_02_a_relay_connects_and_formats_the_card)
{
	mf_sim_ble_connect("AA:BB:CC:DD:EE:01");
	run_ms(20);
	drain();
	zassert_true(nmsgs >= 2, "capability and status on connect, got %d", nmsgs);
	zassert_not_null(strstr(msgs[0], "\"device_id\":\"dk2-"), "%s", msgs[0]);
	zassert_not_null(strstr(msgs[0], "\"model\":\"Omi DK2\""), "%s", msgs[0]);
	zassert_equal(mf_sim_ble_interval_ms(), 0, "a held device does not advertise");

	send_cmd("{\"cmd\":\"format_card\",\"confirmed\":true}");
	zassert_true(mf_app_store(app)->mounted, "the ring is mounted after the owner's confirmation");
	drain();
	zassert_true(nmsgs >= 1, "the relay is told the result");
}

/* The microphone plays speech: the detector starts a recording and the ring holds a segment that verifies against its hash. */
ZTEST(mf_app, test_03_speech_is_recorded_into_the_ring)
{
	mf_seg_t segs[8];
	int n;

	mf_app_events(app);
	run_ms(8000);
	zassert_true(mf_app_events(app) & MF_EV_AMBIENT_STARTED, "speech must start a recording");
	zassert_true(mf_app_frames(app) > 300);
	mf_app_shutdown(app);
	n = mf_store_list(mf_app_store(app), segs, 8);
	zassert_true(n >= 1, "a segment is in the ring");
	zassert_equal(segs[0].klass, MF_CLASS_NORMAL);
	zassert_true(segs[0].length_ms > 2000);
	zassert_ok(mf_store_verify(mf_app_store(app), segs[0].rec, segs[0].seq), "its bytes match its hash");

	/* and the packets in it are Opus: walk them as the server will (u16 length, u16 counter, payload) and decode every one */
	static uint8_t bytes[65536], dec_mem[65536] __aligned(8);
	static int16_t pcm[MF_FRAME_SAMPLES];
	OpusDecoder *dec = (OpusDecoder *)dec_mem;
	double energy = 0;
	uint32_t pos = 0, packets = 0;

	zassert_true(segs[0].length_bytes <= sizeof(bytes));
	zassert_equal(mf_store_read(mf_app_store(app), segs[0].rec, segs[0].seq, 0, bytes, segs[0].length_bytes), (int)segs[0].length_bytes);
	zassert_equal(opus_decoder_init(dec, 16000, 1), OPUS_OK);
	while (pos < segs[0].length_bytes) {
		uint16_t len = (uint16_t)(bytes[pos] | (bytes[pos + 1] << 8));
		uint16_t counter = (uint16_t)(bytes[pos + 2] | (bytes[pos + 3] << 8));

		zassert_true(len > 0 && pos + MF_PACKET_HEADER + len <= segs[0].length_bytes, "packet %u at %u", packets, pos);
		zassert_equal(counter, (uint16_t)(packets & 0xFFFF), "the packet counter counts");
		zassert_equal(opus_decode(dec, bytes + pos + MF_PACKET_HEADER, len, pcm, MF_FRAME_SAMPLES, 0), MF_FRAME_SAMPLES);
		for (int i = 0; i < MF_FRAME_SAMPLES; i++) {
			energy += (double)pcm[i] * pcm[i];
		}
		pos += MF_PACKET_HEADER + len;
		packets++;
	}
	zassert_equal(packets, segs[0].packets, "every packet of the segment was decoded");
	zassert_true(energy / ((double)packets * MF_FRAME_SAMPLES) > 500.0 * 500.0, "what comes out is speech, not silence");
}

/* The application restarts (a reboot): the ring on the card is found again and the numbering carries on. */
ZTEST(mf_app, test_04_a_restart_finds_the_ring)
{
	mf_seg_t before[8], after[8];
	int nb = mf_store_list(mf_app_store(app), before, 8);

	zassert_ok(mf_app_init(app, mf_app_model()));
	zassert_equal(mf_app_mount_result(app), MF_MOUNT_OK);
	int na = mf_store_list(mf_app_store(app), after, 8);

	zassert_equal(na, nb);
	zassert_equal(after[0].rec, before[0].rec);
	zassert_equal(memcmp(after[0].sha256, before[0].sha256, 32), 0);
}

/* Tap, speak, tap: a memo is kept, the priority schedule starts, and the relay is offered the memo first. */
ZTEST(mf_app, test_05_the_memo_gesture_makes_a_memo_and_priority_advertising)
{
	mf_seg_t segs[8];

	run_ms(1000);
	mf_app_events(app);
	mf_sim_button_set(true);
	run_ms(100);
	mf_sim_button_set(false);
	run_ms(1500);                                   /* past the 400 ms tap window: not a double tap */
	zassert_true(mf_app_store(app)->mounted, "mounted %d state %d", mf_app_store(app)->mounted, mf_app_store(app)->state);
	zassert_true(mf_sim_pulses(MF_PULSE_SHORT) >= 1, "a single pulse says the memo started (frames %u, events %x, rec %d, audio %llu)",
		     mf_app_frames(app), mf_app_events(app), mf_app_dev(app)->recording, mf_sim_audio_frames());
	run_ms(2000);
	mf_sim_button_set(true);
	run_ms(100);
	mf_sim_button_set(false);
	run_ms(200);
	zassert_true(mf_app_events(app) & MF_EV_MEMO_KEPT, "the second tap keeps the memo");
	zassert_true(mf_sim_pulses(MF_PULSE_DOUBLE) >= 1, "a double pulse says it ended");
	zassert_true(mf_sim_ble_interval_ms() > 0 && mf_sim_ble_interval_ms() <= 250, "priority advertising, got %u", mf_sim_ble_interval_ms());

	mf_app_shutdown(app);
	int n = mf_store_list(mf_app_store(app), segs, 8);
	bool memo = false;

	for (int i = 0; i < n; i++) {
		memo = memo || segs[i].klass == MF_CLASS_INSTRUCTION;
	}
	zassert_true(memo, "the memo is in the ring");

	/* the advertisement's manufacturer data says a memo waits (core/mf_adv.h), nobody holds the device */
	run_ms(3000);
	uint8_t mfg[MF_ADV_MFG_LEN];

	zassert_equal(mf_sim_ble_mfg(mfg, sizeof(mfg)), MF_ADV_MFG_LEN, "the port was given the manufacturer data");
	zassert_equal(mfg[0], 6);
	zassert_equal(mfg[1], 0xFF);
	zassert_equal(mfg[2] | (mfg[3] << 8), 0xFFFF);
	zassert_equal(mfg[4], 1, "layout version");
	zassert_equal(mfg[5], 0xFF, "nothing holds it");
	zassert_equal(mfg[6], MF_ADV_RANK_MEMO, "a memo waits");

	mf_sim_ble_connect("AA:BB:CC:DD:EE:02");
	run_ms(20);
	drain();
	zassert_true(any_msg_has("instruction"), "the memo is offered to the relay");
	send_cmd("{\"cmd\":\"set_time\",\"wall_ms\":1790000000000}");
	drain();
	zassert_true(any_msg_has("\"policy_version\""), "a status follows every command");
	zassert_equal(mf_sim_ble_mfg(mfg, sizeof(mfg)), MF_ADV_MFG_LEN);
	zassert_equal(mfg[5], 0, "the relay that connected is the first of the order: its index shows");
	mf_sim_ble_disconnect();
	run_ms(20);
	mf_sim_ble_mfg(mfg, sizeof(mfg));
	zassert_equal(mfg[5], 0xFF, "free again");
}

/* what the store holds that is waiting, as the rank byte says it */
static uint8_t expected_rank(bool pressure)
{
	mf_seg_t segs[32];
	int n = mf_store_list(mf_app_store(app), segs, 32);
	uint32_t memos = 0, ctx = 0, normal = 0;

	for (int i = 0; i < n; i++) {
		if (segs[i].state != MF_SEG_NEW || (segs[i].flags & (MF_SEGF_OPEN | MF_SEGF_DROPPED))) {
			continue;
		}
		memos += segs[i].klass == MF_CLASS_INSTRUCTION;
		ctx += segs[i].klass == MF_CLASS_CONTEXT;
		normal += segs[i].klass == MF_CLASS_NORMAL;
	}
	return mf_adv_rank(memos, ctx, normal, pressure);
}

/* The offer request: the relay asks what the recorder offers instead of waiting for the notes after a connect. Memo first, context newest
 * first, pages of two with a total, the entries carry their size, and the manufacturer data falls as the relay takes the segments. */
ZTEST(mf_app, test_05b_a_relay_asks_for_the_offer_and_the_rank_byte_follows)
{
	mf_seg_t segs[32];
	uint8_t mfg[MF_ADV_MFG_LEN];
	char cmd[160], want[64];
	int n = mf_store_list(mf_app_store(app), segs, 32);

	mf_sim_ble_connect("AA:BB:CC:DD:EE:0B");
	run_ms(20);
	drain();
	send_cmd("{\"cmd\":\"offer\",\"reason\":\"manual\",\"start\":0,\"tag\":31}");
	drain();
	zassert_true(nmsgs >= 2, "the note, then the status");
	zassert_not_null(strstr(msgs[0], "\"note\":\"offer\""), "%s", msgs[0]);
	zassert_not_null(strstr(msgs[0], "\"tag\":31"));
	zassert_not_null(strstr(msgs[0], "\"start\":0"));
	zassert_not_null(strstr(msgs[0], "\"class\":\"instruction\""), "the memo is the first entry: %s", msgs[0]);
	zassert_not_null(strstr(msgs[0], "\"size\":"));
	zassert_is_null(strstr(msgs[0], "\"device_id\""), "the link already says which device");

	const char *tot = strstr(msgs[0], "\"total\":");

	zassert_not_null(tot);
	int total = atoi(tot + 8);

	zassert_true(total >= 1);
	/* the pages cover the list: ask for each, count the entries, and check that no entry of a later page is a memo again */
	int entries = 0, memos = 0;

	for (int start = 0; start < total; start += MF_OFFER_PAGE) {
		snprintf(cmd, sizeof(cmd), "{\"cmd\":\"offer\",\"reason\":\"manual\",\"start\":%d,\"tag\":%d}", start, 40 + start);
		send_cmd(cmd);
		drain();
		zassert_not_null(strstr(msgs[0], "\"note\":\"offer\""));
		snprintf(want, sizeof(want), "\"tag\":%d", 40 + start);
		zassert_not_null(strstr(msgs[0], want));
		for (const char *p = msgs[0]; (p = strstr(p, "\"recording_id\":")) != NULL; p++) {
			entries++;
		}
		for (const char *p = msgs[0]; (p = strstr(p, "\"class\":\"instruction\"")) != NULL; p++) {
			memos++;
		}
	}
	zassert_equal(entries, total, "the pages hold exactly the total");
	zassert_equal(memos, 1, "one memo in the list");
	snprintf(cmd, sizeof(cmd), "{\"cmd\":\"offer\",\"reason\":\"manual\",\"start\":%d,\"tag\":99}", (total / MF_OFFER_PAGE + 1) * MF_OFFER_PAGE);
	send_cmd(cmd);
	drain();
	snprintf(want, sizeof(want), "\"segments\":[],\"start\":%d", (total / MF_OFFER_PAGE + 1) * MF_OFFER_PAGE);
	zassert_not_null(strstr(msgs[0], want), "past the end: an empty page that still says the total: %s", msgs[0]);
	snprintf(want, sizeof(want), "\"total\":%d", total);
	zassert_not_null(strstr(msgs[0], want));

	/* the relay takes the memo: the rank byte falls to what is left, whatever that is */
	for (int i = 0; i < n; i++) {
		if (segs[i].klass == MF_CLASS_INSTRUCTION && segs[i].state == MF_SEG_NEW) {
			snprintf(cmd, sizeof(cmd), "{\"cmd\":\"mark_sent\",\"segments\":[{\"recording_id\":\"r%u\",\"seqs\":[%u]}]}", segs[i].rec, segs[i].seq);
			send_cmd(cmd);
		}
	}
	run_ms(20);
	mf_sim_ble_mfg(mfg, sizeof(mfg));
	zassert_equal(mfg[6], expected_rank(false));
	zassert_not_equal(mfg[6], MF_ADV_RANK_MEMO, "the memo was taken");
	zassert_equal(mfg[5], mf_dev_holder_index(mf_app_dev(app)), "this relay holds it");

	/* storage at or over the warn level moves a waiting backlog up to rank 2 */
	mf_app_dev(app)->policy.storage.warn_pct = 0;
	mf_app_dev(app)->policy.storage.full_pct = 100;
	send_cmd("{\"cmd\":\"set_time\",\"wall_ms\":1790000000001}");        /* any command makes the device look again */
	run_ms(20);
	mf_sim_ble_mfg(mfg, sizeof(mfg));
	zassert_equal(mfg[6], expected_rank(true));
	if (expected_rank(false) == MF_ADV_RANK_BACKLOG) {
		zassert_equal(mfg[6], MF_ADV_RANK_PRESSURE);
	}
	mf_app_dev(app)->policy.storage.warn_pct = 80;
	mf_sim_ble_disconnect();
	run_ms(20);
}

/* ---------------------------------------------------------------- the relay reads a segment (core/mf_xfer.h)
 *
 * This is the relay's side of the transfer, small: ask for a range, check every frame's CRC, keep what is contiguous, ask again from the
 * first byte it does not hold. The segment is the one test_03 recorded. */

static uint8_t got[65536];
static uint32_t have;                             /* bytes held, contiguous from 0 */
static int good_frames, bad_frames;

static void relay_ask(const mf_seg_t *g, uint32_t offset, uint16_t tag, uint16_t chunk)
{
	char cmd[200];

	snprintf(cmd, sizeof(cmd), "{\"chunk\":%u,\"cmd\":\"read_segment\",\"length\":4000000,\"offset\":%u,\"recording_id\":\"r%u\",\"seq\":%u,\"tag\":%u}",
		 chunk, offset, g->rec, g->seq, tag);
	send_cmd(cmd);
}

/* Takes frames off the data characteristic for up to `ms` of simulated time, or until `stop_after` frames (0 for no limit) or the end of
 * the range. Returns true when the frame that ended the segment arrived. */
static bool relay_collect(uint16_t tag, uint32_t ms, int stop_after)
{
	uint8_t frame[MF_XFER_FRAME_MAX];
	int taken = 0;

	for (uint32_t t = 0; t < ms; t += 5) {
		size_t n;

		run_ms(5);
		while ((n = mf_sim_ble_take_data(frame, sizeof(frame))) > 0) {
			mf_xfer_frame_t f;

			if (mf_xfer_parse(frame, n, &f) != 0 || f.tag != tag) {
				bad_frames++;
				continue;
			}
			good_frames++;
			if (f.offset == have) {               /* in order: keep it; anything else is a hole the relay asks about again */
				memcpy(got + have, f.payload, f.length);
				have += f.length;
			}
			if (f.flags & MF_XFER_F_SEG_END) {
				return true;
			}
			if (stop_after && ++taken >= stop_after) {
				return false;
			}
		}
	}
	return false;
}

ZTEST(mf_app, test_06_a_segment_is_read_in_chunks_and_a_dropped_link_resumes)
{
	mf_seg_t segs[8], g;
	mf_sha256_t sha;
	uint8_t digest[32];
	int n = mf_store_list(mf_app_store(app), segs, 8);
	int pick = -1;

	for (int i = 0; i < n; i++) {                         /* the longest closed segment nobody has touched */
		if (!(segs[i].flags & (MF_SEGF_OPEN | MF_SEGF_DROPPED)) && segs[i].state == MF_SEG_NEW &&
		    (pick < 0 || segs[i].length_bytes > segs[pick].length_bytes)) {
			pick = i;
		}
	}
	zassert_true(pick >= 0, "test_03 left a closed segment in the ring");
	g = segs[pick];
	zassert_true(g.length_bytes > 4000 && g.length_bytes <= sizeof(got), "%u bytes", g.length_bytes);

	/* the link carries 247 - 3 bytes; the relay asks for chunks of 400, the device clamps them to what fits in one notification */
	mf_sim_ble_connect("AA:BB:CC:DD:EE:03");
	run_ms(20);
	drain();
	relay_ask(&g, 0, 9, 400);
	drain();
	{
		char want[64];

		snprintf(want, sizeof(want), "\"size\":%u", g.length_bytes);
		zassert_true(any_msg_has("\"note\":\"segment_read\"") && any_msg_has("\"status\":\"ok\"") && any_msg_has(want), "the answer comes first");
	}
	have = 0;
	zassert_false(relay_collect(9, 2000, 6), "six frames, then the link drops");
	zassert_true(have > 0 && have < g.length_bytes);
	uint32_t held = have;

	mf_sim_ble_disconnect();                              /* mid segment */
	run_ms(50);
	zassert_equal(mf_sim_ble_take_data(got + have, 1), 0, "frames the link had not delivered are gone with it");

	/* the relay is back: it asks from the first byte it does not hold */
	mf_sim_ble_connect("AA:BB:CC:DD:EE:03");
	run_ms(20);
	drain();
	relay_ask(&g, held, 10, 400);
	zassert_true(relay_collect(10, 5000, 0), "the segment's last frame arrives");
	zassert_equal(have, g.length_bytes, "every byte, once");
	zassert_equal(bad_frames, 0);
	mf_sha256_init(&sha);
	mf_sha256_update(&sha, got, have);
	mf_sha256_final(&sha, digest);
	zassert_mem_equal(digest, g.sha256, 32, "the bytes the relay holds are the bytes the index entry hashes");

	/* confirm then delete: reading changed nothing; mark_sent and the server's confirmation are what move the segment, each acknowledged */
	zassert_equal(mf_store_find(mf_app_store(app), g.rec, g.seq, &g), 0);
	zassert_equal(g.state, MF_SEG_NEW, "reading deletes nothing and changes nothing");
	{
		char cmd[200];

		snprintf(cmd, sizeof(cmd), "{\"cmd\":\"mark_sent\",\"segments\":[{\"recording_id\":\"r%u\",\"seqs\":[%u]}]}", g.rec, g.seq);
		drain();
		send_cmd(cmd);
		drain();
		zassert_true(any_msg_has("\"cmd\":\"mark_sent\"") && any_msg_has("\"note\":\"ack\""), "mark_sent is acknowledged");
		zassert_equal(mf_store_find(mf_app_store(app), g.rec, g.seq, &g), 0);
		zassert_equal(g.state, MF_SEG_SENT);
		snprintf(cmd, sizeof(cmd), "{\"cmd\":\"confirm\",\"segments\":[{\"recording_id\":\"r%u\",\"seqs\":[%u]}]}", g.rec, g.seq);
		send_cmd(cmd);
		drain();
		zassert_true(any_msg_has("\"cmd\":\"confirm\"") && any_msg_has("\"note\":\"ack\""), "confirm is acknowledged");
		zassert_equal(mf_store_find(mf_app_store(app), g.rec, g.seq, &g), 0);
		zassert_equal(g.state, MF_SEG_CONFIRMED);
		send_cmd(cmd);                                  /* a repeat (the relay did not see the ack) is harmless and acknowledged again */
		drain();
		zassert_true(any_msg_has("\"note\":\"ack\""));
	}

	/* a range that does not exist is an answer, not silence, and sends no frames */
	relay_ask(&g, g.length_bytes + 1, 11, 100);
	drain();
	zassert_true(any_msg_has("\"status\":\"bad_range\""), "an offset past the end");
	run_ms(50);
	zassert_equal(mf_sim_ble_take_data(got, 1), 0);
	mf_sim_ble_disconnect();
}

/* ---------------------------------------------------------------- the recording rules survive a reboot (core/mf_settings.h) */

static void send_policy(const mf_policy_t *p)
{
	char json[1024], cmd[1100];

	zassert_true(mf_policy_json(p, json, sizeof(json)) > 0);
	snprintf(cmd, sizeof(cmd), "{\"cmd\":\"set_policy\",\"policy\":%s}", json);
	send_cmd(cmd);
}

static void reboot(void)
{
	mf_app_shutdown(app);
	zassert_ok(mf_app_init(app, mf_app_model()));
}

ZTEST(mf_app, test_07_the_recording_rules_survive_a_reboot)
{
	mf_policy_t p;
	const mf_policy_t *in_force;

	/* a wearable that was never configured runs on the defaults */
	reboot();
	in_force = &mf_app_dev(app)->policy;
	zassert_equal(in_force->version, 1);
	zassert_equal(in_force->ptt.gesture, MF_MEMO_GESTURE_TAP);

	/* a relay sends rules: push to talk, upload only while charging, a more sensitive speech detector, a calmer advertising schedule */
	mf_policy_default(&p, 7);
	p.ptt.gesture = MF_MEMO_GESTURE_PTT;
	p.upload.mode = MF_UPLOAD_CHARGING;
	p.upload.burst_minutes = 90;
	p.detector.threshold_db = 14;
	p.detector.hangover_s = 20;
	p.detector.preroll_s = 4;
	p.adv.steps[0] = (mf_adv_step_t){45, 150};
	p.adv.fast_reset_s = 50;
	p.adv.sleep_off_s = 120;
	mf_sim_ble_connect("AA:BB:CC:DD:EE:04");
	run_ms(20);
	send_policy(&p);
	mf_sim_ble_disconnect();

	reboot();
	in_force = &mf_app_dev(app)->policy;
	zassert_equal(in_force->version, 7, "the version the relay compares against comes back too");
	zassert_equal(in_force->ptt.gesture, MF_MEMO_GESTURE_PTT);
	zassert_equal(in_force->upload.mode, MF_UPLOAD_CHARGING);
	zassert_equal(in_force->upload.burst_minutes, 90);
	zassert_equal(in_force->detector.threshold_db, 14);
	zassert_equal(in_force->detector.hangover_s, 20);
	zassert_equal(in_force->detector.preroll_s, 4);
	zassert_equal(in_force->adv.steps[0].until_s, 45);
	zassert_equal(in_force->adv.steps[0].interval_ms, 150);
	zassert_equal(in_force->adv.fast_reset_s, 50);
	zassert_equal(in_force->adv.sleep_off_s, 120);

	/* a damaged record (here: one flipped bit) is refused, the defaults come back, and the next policy from a relay mends it */
	{
		uint8_t blob[MF_SETTINGS_MAX];
		const mf_kv_t *kv = &mf_app_hal(app)->kv;
		int len = kv->read(kv->ctx, blob, sizeof(blob));

		zassert_true(len > 0);
		blob[len / 2] ^= 0x10;
		zassert_ok(kv->write(kv->ctx, blob, (size_t)len));
	}
	reboot();
	zassert_equal(mf_app_dev(app)->policy.version, 1, "damaged rules are not guessed at");
	mf_sim_ble_connect("AA:BB:CC:DD:EE:04");
	run_ms(20);
	send_policy(&p);
	mf_sim_ble_disconnect();
	reboot();
	zassert_equal(mf_app_dev(app)->policy.version, 7);

	/* the factory reset */
	zassert_ok(mf_app_hal(app)->kv.erase(mf_app_hal(app)->kv.ctx));
	reboot();
	zassert_equal(mf_app_dev(app)->policy.version, 1);
}

/* the sensor's wake up event takes advertising back to fast, the same as speech or a button press. */
ZTEST(mf_app, test_08_motion_takes_advertising_back_to_fast)
{
	reboot();
	run_ms(130000);
	zassert_true(mf_sim_ble_interval_ms() >= 500, "settled into the slower schedule, got %u", mf_sim_ble_interval_ms());
	mf_sim_motion();
	run_ms(50);
	zassert_true(mf_sim_ble_interval_ms() > 0 && mf_sim_ble_interval_ms() <= 100, "fast again, got %u", mf_sim_ble_interval_ms());
}

/* The host stack holds a disconnected connection for a while, and refuses to advertise until it is released. The device must be
 * advertising again after every disconnect, with the stack reporting the release (the recycled callback) and with the report lost. */
ZTEST(mf_app, test_09_advertising_returns_after_a_disconnect)
{
	reboot();
	run_ms(500);
	zassert_true(mf_sim_ble_interval_ms() > 0, "advertising before the link");
	for (int i = 0; i < 3; i++) {
		mf_sim_ble_connect("AA:BB:CC:DD:EE:09");
		run_ms(20);
		zassert_equal(mf_sim_ble_interval_ms(), 0, "no advertising while linked");
		mf_sim_ble_disconnect();
		run_ms(60);
		zassert_true(mf_sim_ble_interval_ms() > 0, "advertising again after disconnect %d, the stack reported the release", i);
	}
}

/* A relay powers the device off. The acknowledgement leaves first; the wake is armed only after the button is released,
 * for long enough to ignore bounce; a button that never comes up arms the wake on its release. */
static unsigned int po_count(void)
{
	return mf_sim_power_offs(NULL);
}

ZTEST(mf_app, test_11_power_off_is_acknowledged_first_and_waits_for_the_button)
{
	bool on_release = true;
	unsigned int before;

	reboot();
	mf_sim_button_set(false);
	run_ms(100);
	before = po_count();
	mf_sim_ble_connect("AA:BB:CC:DD:EE:0B");
	run_ms(20);
	drain();
	mf_sim_button_set(true);                          /* the owner is still holding the button */
	send_cmd("{\"cmd\":\"power_off\",\"confirmed\":true}");
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"power_off\",\"note\":\"ack\"}"), "acknowledged before anything else");
	zassert_true(mf_app_powering_off(app));
	zassert_equal(po_count(), before, "not at once");
	run_ms(3000);                                     /* grace time over, button still held */
	zassert_equal(po_count(), before, "a held button never arms the wake");
	mf_sim_button_set(false);
	run_ms(30);
	zassert_equal(po_count(), before, "the release is not trusted until it has settled");
	run_ms(200);
	zassert_equal(po_count(), before + 1, "powered off once the button was up");
	zassert_false(mf_app_powering_off(app));
	(void)mf_sim_power_offs(&on_release);
	zassert_false(on_release, "the wake is a press");
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_12_a_jammed_button_wakes_on_release)
{
	bool on_release = false;
	unsigned int before;

	reboot();
	mf_sim_button_set(false);
	run_ms(100);
	before = po_count();
	mf_sim_ble_connect("AA:BB:CC:DD:EE:0C");
	run_ms(20);
	mf_sim_button_set(true);
	send_cmd("{\"cmd\":\"power_off\",\"confirmed\":true}");
	run_ms(6000);                                     /* run_ms takes a little more simulated time than it is given */
	zassert_equal(po_count(), before, "still waiting for the button");
	run_ms(8000);
	zassert_equal(po_count(), before + 1, "a button held for 10 s no longer stops the power off");
	(void)mf_sim_power_offs(&on_release);
	zassert_true(on_release, "the wake is the release");
	mf_sim_button_set(false);
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_13_power_off_needs_the_confirmation_and_a_board_that_can)
{
	unsigned int before;
	mf_hal_t *hal = (mf_hal_t *)mf_app_hal(app);
	int (*saved)(void *, bool);

	reboot();
	mf_sim_button_set(false);
	run_ms(100);
	before = po_count();
	mf_sim_ble_connect("AA:BB:CC:DD:EE:0D");
	run_ms(20);
	drain();
	send_cmd("{\"cmd\":\"power_off\"}");
	run_ms(1500);
	drain();
	zassert_false(any_msg_has("\"note\":\"ack\""), "refused without the owner's confirmation");
	zassert_equal(po_count(), before);
	saved = hal->power.power_off;
	hal->power.power_off = NULL;                      /* a board that cannot power itself off */
	send_cmd("{\"cmd\":\"power_off\",\"confirmed\":true}");
	run_ms(1500);
	drain();
	zassert_false(any_msg_has("\"note\":\"ack\""), "no acknowledgement from a board that cannot do it");
	zassert_false(mf_app_powering_off(app));
	zassert_equal(po_count(), before);
	hal->power.power_off = saved;
	mf_sim_ble_disconnect();
}

/* Omi commit cb00122c2: a low cell powers the device off only after three readings in a row, one a minute, and never while a cable is in. */
ZTEST(mf_app, test_14_a_critical_battery_powers_off_after_three_readings_and_never_on_the_charger)
{
	unsigned int before;

	reboot();
	mf_sim_button_set(false);
	mf_sim_power_set(100, false);
	run_ms(100);
	before = po_count();

	mf_sim_power_set(10, true);                       /* 3385 mV on the charger: the cell is filling, not empty */
	run_ms(200000);
	zassert_equal(po_count(), before, "never while charging");

	mf_sim_power_set(10, false);                      /* the cable is out: the first low reading is at the next look, within a minute */
	run_ms(90000);
	zassert_equal(po_count(), before, "two readings are not enough");
	run_ms(95000);                                    /* the third reading is at most 180 s after the cable went out */
	zassert_equal(po_count(), before + 1, "the third reading in a row powers off");

	reboot();
	mf_sim_power_set(100, false);
	run_ms(200000);
	zassert_equal(po_count(), before + 1, "a full cell is left alone");
}

ZTEST(mf_app, test_10_advertising_returns_when_the_release_is_never_reported)
{
	reboot();
	run_ms(500);
	mf_sim_ble_set_recycle(250, false);                 /* room appears after 250 ms but nobody says so */
	mf_sim_ble_connect("AA:BB:CC:DD:EE:0A");
	run_ms(20);
	mf_sim_ble_disconnect();
	run_ms(100);
	zassert_equal(mf_sim_ble_interval_ms(), 0, "refused while the stack holds the connection");
	run_ms(400);
	zassert_true(mf_sim_ble_interval_ms() > 0, "the retry timer found the room");
	mf_sim_ble_set_recycle(5, true);
}

/* ---------------------------------------------------------------- the capture command (docs/protocol-capture.md) */

/* The segments of one recording number, as the ring holds them. */
static int segments_of(uint32_t rec, mf_seg_t *out, int max)
{
	mf_seg_t all[32];
	int n = mf_store_list(mf_app_store(app), all, 32), k = 0;

	for (int i = 0; i < n && k < max; i++) {
		if (all[i].rec == rec) {
			out[k++] = all[i];
		}
	}
	return k;
}

static void capture_rig(const char *peer)
{
	reboot();
	mf_sim_button_set(false);
	mf_sim_power_set(100, false);
	run_ms(100);
	mf_sim_ble_connect(peer);
	run_ms(20);
	send_cmd("{\"cmd\":\"set_time\",\"wall_ms\":1790000000000}");
	drain();
}

ZTEST(mf_app, test_15_a_capture_command_records_a_meeting_until_a_stop_and_answers_both)
{
	mf_seg_t segs[8];
	char json[1024];
	int n;

	capture_rig("AA:BB:CC:DD:EE:15");
	send_cmd("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r700\"}");
	drain();
	zassert_true(any_msg_has("\"by\":\"command\"") && any_msg_has("\"note\":\"capture\"") && any_msg_has("\"state\":\"started\""), "the relay is told it started");
	zassert_true(any_msg_has("\"capture\":{\"elapsed_s\":"), "the status that follows every command says a capture runs");
	run_ms(6000);
	send_cmd("{\"cmd\":\"capture\",\"on\":false}");
	drain();
	zassert_true(any_msg_has("\"reason\":\"owner\"") && any_msg_has("\"state\":\"stopped\"") && any_msg_has("\"recording_id\":\"r700\""), "and that it stopped");
	zassert_false(mf_app_dev(app)->capture.active);

	n = segments_of(700, segs, 8);
	zassert_true(n >= 1, "the meeting is in the ring under the server's number");
	zassert_equal(segs[0].klass, MF_CLASS_MEETING);
	zassert_true(segs[0].flags & MF_SEGF_HAS_ANCHOR, "with the normal anchor");
	zassert_true(segs[0].length_ms >= 5000, "%u ms", segs[0].length_ms);
	zassert_ok(mf_store_verify(mf_app_store(app), segs[0].rec, segs[0].seq), "its bytes match its hash");
	zassert_true(mf_segment_json("x-1", &segs[0], json, sizeof(json)) > 0);
	zassert_not_null(strstr(json, "\"class\":\"meeting\""));
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_16_it_stops_by_itself_at_max_s_and_on_a_long_press_and_says_why)
{
	capture_rig("AA:BB:CC:DD:EE:16");
	send_cmd("{\"cmd\":\"capture\",\"max_s\":3,\"on\":true,\"recording_id\":\"r8001\"}");
	drain();
	zassert_true(any_msg_has("\"state\":\"started\""), "started: %d messages, first %s", nmsgs, nmsgs ? msgs[0] : "-");
	run_ms(4500);
	drain();
	zassert_true(any_msg_has("\"by\":\"device\"") && any_msg_has("\"reason\":\"max_length\""), "the device tells the relay it stopped at max_s: %d messages, first %s, last %s",
		     nmsgs, nmsgs ? msgs[0] : "-", nmsgs ? msgs[nmsgs - 1] : "-");
	zassert_false(mf_app_dev(app)->capture.active);

	send_cmd("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r8101\"}");
	drain();
	zassert_true(any_msg_has("\"state\":\"started\""), "started: %d messages, first %s", nmsgs, nmsgs ? msgs[0] : "-");
	mf_sim_button_set(true);                          /* held: a memo capture begins at the press and is dropped when the hold turns out to be a stop */
	run_ms(1200);
	drain();
	zassert_true(mf_app_dev(app)->capture.active, "not yet: %d messages, last %s", nmsgs, nmsgs ? msgs[nmsgs - 1] : "-");
	run_ms(4000);
	drain();
	zassert_false(mf_app_dev(app)->capture.active, "a long press stops it");
	zassert_true(any_msg_has("\"reason\":\"button\""));
	mf_sim_button_set(false);
	run_ms(500);
	zassert_false(mf_app_dev(app)->memo_pending, "and the press that stopped it made no memo");
	zassert_false(mf_sim_ble_window(), "and a hold that lasted past 5 s, begun while a meeting ran, opened no pairing window");
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_17_power_off_during_a_capture_closes_the_segment_cleanly)
{
	mf_seg_t segs[8];
	unsigned int before = po_count();
	int n;

	capture_rig("AA:BB:CC:DD:EE:17");
	send_cmd("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r8003\"}");
	run_ms(3000);
	send_cmd("{\"cmd\":\"power_off\",\"confirmed\":true}");
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"power_off\",\"note\":\"ack\"}"), "the power off is acknowledged first");
	run_ms(1500);
	drain();
	zassert_false(mf_app_dev(app)->capture.active, "the capture ended with the power off (its note is best effort: the radio stops right after)");
	zassert_equal(po_count(), before + 1);
	n = segments_of(8003, segs, 8);
	zassert_true(n >= 1);
	zassert_false(segs[0].flags & MF_SEGF_OPEN, "closed");
	zassert_ok(mf_store_verify(mf_app_store(app), segs[0].rec, segs[0].seq));
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_18_a_lost_relay_changes_nothing_and_the_meeting_is_offered_after_it)
{
	mf_seg_t segs[8];
	int n;

	capture_rig("AA:BB:CC:DD:EE:18");
	mf_app_dev(app)->policy.upload.mode = MF_UPLOAD_IMMEDIATE;
	send_cmd("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r8201\"}");
	drain();
	zassert_true(any_msg_has("\"state\":\"started\""), "started: %d messages, first %s", nmsgs, nmsgs ? msgs[0] : "-");
	run_ms(2000);
	mf_sim_ble_disconnect();
	run_ms(5000);
	zassert_true(mf_app_dev(app)->capture.active, "it records on, to the card");
	mf_sim_ble_connect("AA:BB:CC:DD:EE:19");          /* another relay finds the device and sees it in the status */
	run_ms(20);
	drain();
	zassert_true(any_msg_has("\"capture\":{\"elapsed_s\":"), "the status of the new connection says a capture runs");
	send_cmd("{\"cmd\":\"capture\",\"on\":false}");
	drain();
	mf_sim_ble_disconnect();
	run_ms(100);
	mf_sim_ble_connect("AA:BB:CC:DD:EE:19");
	run_ms(20);
	drain();
	zassert_true(any_msg_has("\"class\":\"meeting\""), "the closed meeting is offered with its class");
	n = segments_of(8201, segs, 8);
	zassert_true(n >= 1 && segs[0].length_ms >= 6000, "the part recorded with no relay is in it");
	mf_sim_ble_disconnect();
}

/* ---------------------------------------------------------------- pairing (core/mf_pair.h) through the application and the port's stand in */

static void hold_ms(uint32_t ms)
{
	mf_sim_button_set(true);
	run_ms(ms);
	mf_sim_button_set(false);
	run_ms(100);
}

static void expect_adv_matches_the_device(bool bonded)
{
	uint8_t seen[MF_ADV_MFG_LEN], real[MF_ADV_MFG_LEN];

	zassert_equal(mf_sim_ble_mfg(seen, sizeof(seen)), MF_ADV_MFG_LEN);
	(void)mf_dev_adv_mfg(mf_app_dev(app), real);
	if (!bonded) {
		mf_adv_mfg_hide(real);
	}
	zassert_mem_equal(seen, real, sizeof(seen), "the advertisement is what a %s recorder says", bonded ? "bonded" : "recorder with no bond");
}

ZTEST(mf_app, test_19_pairing_needs_the_hold_in_a_quiet_moment_and_one_press)
{
	unsigned int doubles, longs, shorts, unpairs0 = mf_sim_ble_unpairs();

	mf_sim_ble_set_bonded(true);                      /* an earlier test held the button for long and forgot the bond */
	reboot();
	mf_sim_audio_quiet(true);                         /* the voice would keep the ambient recorder open, and an open recording blocks the hold */
	mf_sim_button_set(false);
	mf_sim_power_set(100, false);
	run_ms(8000);
	zassert_true(mf_sim_ble_bonded(), "the stand in starts with a bond, as a recorder that was paired before");
	zassert_false(mf_sim_ble_window(), "the window is closed after a start");
	zassert_false(mf_sim_ble_pair(), "a phone that asks with the window closed is refused");

	/* a hold of 4 s does nothing */
	hold_ms(4000);
	zassert_false(mf_sim_ble_window());
	run_ms(6000);                                     /* the first press of that hold began a memo capture; with no speech it is discarded at 5 s, and only then is the recorder idle again */

	/* 10 s forgets every bond, and the advertisement then says nothing about the recorder */
	longs = mf_sim_pulses(MF_PULSE_LONG);
	hold_ms(10500);
	zassert_equal(mf_sim_ble_unpairs(), unpairs0 + 1, "one hold, one unpair");
	zassert_false(mf_sim_ble_bonded());
	zassert_false(mf_sim_ble_window(), "the window closes with the bonds");
	zassert_true(mf_sim_pulses(MF_PULSE_LONG) > longs, "a long pulse says the bonds are gone");
	run_ms(500);
	expect_adv_matches_the_device(false);

	/* 5 s opens the window, two short pulses say so, and the hold left no memo */
	mf_app_events(app);
	doubles = mf_sim_pulses(MF_PULSE_DOUBLE);
	hold_ms(5400);
	zassert_true(mf_sim_ble_window(), "5 s while nothing records opens the window");
	zassert_true(mf_sim_pulses(MF_PULSE_DOUBLE) > doubles, "two short pulses say so");
	zassert_false(mf_app_events(app) & MF_EV_MEMO_KEPT, "the hold made no memo");
	zassert_false(mf_app_dev(app)->memo_pending);

	/* a phone asks: the recorder waits for one press and reminds the owner */
	shorts = mf_sim_pulses(MF_PULSE_SHORT);
	zassert_true(mf_sim_ble_pair(), "inside the window the request is taken");
	run_ms(3300);
	zassert_true(mf_sim_pulses(MF_PULSE_SHORT) >= shorts + 2, "a short pulse every 1.5 s while it waits");
	zassert_false(mf_sim_ble_bonded(), "no press, no bond");

	/* the press accepts: bonded, window closed, double pulse, and the press was not a memo */
	doubles = mf_sim_pulses(MF_PULSE_DOUBLE);
	mf_app_events(app);
	hold_ms(150);
	run_ms(300);
	zassert_true(mf_sim_ble_bonded(), "one press accepts the code");
	zassert_false(mf_sim_ble_window(), "one pairing closes the window");
	zassert_true(mf_sim_pulses(MF_PULSE_DOUBLE) > doubles, "a double pulse says it worked");
	zassert_false(mf_app_events(app) & MF_EV_MEMO_STARTED, "the accepting press is not a memo");
	expect_adv_matches_the_device(true);

	/* an open window that nobody uses closes after 60 s with a long pulse */
	hold_ms(5400);
	zassert_true(mf_sim_ble_window());
	longs = mf_sim_pulses(MF_PULSE_LONG);
	run_ms(45000);
	zassert_true(mf_sim_ble_window(), "still open before 60 s");
	run_ms(20000);
	zassert_false(mf_sim_ble_window(), "closed after 60 s");
	zassert_true(mf_sim_pulses(MF_PULSE_LONG) > longs);
	zassert_false(mf_sim_ble_pair(), "and a phone is refused again");

	/* a request that nobody answers is cancelled after 30 s */
	hold_ms(5400);
	zassert_true(mf_sim_ble_pair());
	zassert_equal(mf_sim_ble_unpairs(), unpairs0 + 1);
	run_ms(31500);
	zassert_false(mf_sim_ble_window(), "no press in 30 s cancels the pairing");
	mf_sim_audio_quiet(false);
}

/* ---------------------------------------------------------------- sealed audio and signed commands (docs/sec10-protocol.md) */

#include <psa/crypto.h>
#include "mf_auth.h"
#include "mf_b64u.h"
#include "mf_hpke.h"
#include "mf_sec.h"
#include "mf_seal.h"

typedef struct {
	psa_key_id_t sign, dh;
	uint8_t pub[MF_P256_PUB];
} tkey_t;

static tkey_t srv, phone;

/* A key pair the test holds: imported twice, once to sign and once for Diffie-Hellman, as the server holds one key for both. */
static void tkey_new(tkey_t *k)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	uint8_t raw[32];
	size_t n = 0;
	psa_key_id_t gen;

	/* The handles of an earlier test are given back: every enroll_rig made four, and with the update door tests the volatile key slots of the library ran out. */
	if (k->sign != 0) {
		psa_destroy_key(k->sign);
	}
	if (k->dh != 0) {
		psa_destroy_key(k->dh);
	}
	psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&a, 256);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_EXPORT);
	zassert_equal(psa_generate_key(&a, &gen), PSA_SUCCESS);
	zassert_equal(psa_export_key(gen, raw, sizeof(raw), &n), PSA_SUCCESS);
	zassert_equal(n, 32);
	psa_destroy_key(gen);

	a = (psa_key_attributes_t)PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&a, 256);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH);
	psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
	zassert_equal(psa_import_key(&a, raw, 32, &k->sign), PSA_SUCCESS);
	zassert_equal(psa_export_public_key(k->sign, k->pub, sizeof(k->pub), &n), PSA_SUCCESS);
	a = (psa_key_attributes_t)PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&a, 256);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE);
	psa_set_key_algorithm(&a, PSA_ALG_ECDH);
	zassert_equal(psa_import_key(&a, raw, 32, &k->dh), PSA_SUCCESS);
}

static void put64(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++) {
		p[i] = (uint8_t)(v >> (56 - 8 * i));
	}
}

/* The envelope of core/mf_auth.h around `inner`, signed by `k` as `kid` ('s' or 'v'). */
static int sign_cmd(const tkey_t *k, char kid, uint64_t ctr, uint64_t iat, uint64_t exp, const char *inner, char *out, size_t cap)
{
	const char *id = mf_app_dev(app)->cap.device_id;
	size_t il = strlen(id), ml = strlen(inner);
	static uint8_t pre[512];
	uint8_t hash[32], sig[64];
	char b64[100];
	size_t o = 0, n = 0;

	memcpy(pre, MF_AUTH_PREIMAGE_TAG, 10);
	o = 10;
	pre[o++] = 0;
	pre[o++] = (uint8_t)kid;
	pre[o++] = (uint8_t)il;
	memcpy(pre + o, id, il);
	o += il;
	put64(pre + o, ctr);
	put64(pre + o + 8, iat);
	put64(pre + o + 16, exp);
	o += 24;
	zassert_true(o + ml <= sizeof(pre));
	memcpy(pre + o, inner, ml);
	o += ml;
	zassert_equal(psa_hash_compute(PSA_ALG_SHA_256, pre, o, hash, 32, &n), PSA_SUCCESS);
	zassert_equal(psa_sign_hash(k->sign, PSA_ALG_ECDSA(PSA_ALG_SHA_256), hash, 32, sig, 64, &n), PSA_SUCCESS);
	zassert_equal(mf_b64u_encode(sig, 64, b64, sizeof(b64)), 86);
	return snprintf(out, cap, "{\"cmd\":\"signed\",\"ctr\":%llu,\"exp\":%llu,\"iat\":%llu,\"kid\":\"%c\",\"m\":%s,\"sig\":\"%s\"}",
			(unsigned long long)ctr, (unsigned long long)exp, (unsigned long long)iat, kid, inner, b64);
}

#define T0 1790000000ull
static uint64_t ctr_s, ctr_v;

static void send_signed(const char *inner)
{
	char env[700];

	sign_cmd(&srv, 's', ++ctr_s, T0, T0 + 3600, inner, env, sizeof(env));
	send_cmd(env);
}

static void enroll_rig(void)
{
	mf_sec_t *sec = mf_app_sec(app);

	tkey_new(&srv);
	tkey_new(&phone);
	reboot();
	zassert_true(sec->dev_ok, "the recorder made its own key");
	zassert_ok(mf_sec_set_server(sec, srv.pub, phone.pub));
	zassert_true(mf_sec_sealing(sec));
	ctr_s = ctr_v = 0;
	mf_sim_button_set(false);
	mf_sim_power_set(100, false);
	run_ms(100);
	mf_sim_ble_connect("AA:BB:CC:DD:EE:20");
	run_ms(20);
	drain();
}

/* Opens one wrap of a header the way the server (role S) or the phone (role V) does, with a Diffie-Hellman by PSA. */
static int open_wrap(const tkey_t *k, char role, const uint8_t *hdr, size_t hl, uint8_t kseg[16], uint8_t kmac[32])
{
	static const char PREFIX[] = "seg-wrap-v1";
	size_t n = hdr[7], ctx = 8 + n + 8 + 12, o = role == 'S' ? ctx : ctx + MF_P256_PUB + 48 + MF_HPKE_TAG, plen = role == 'S' ? 48 : 16, got = 0;
	uint8_t info[sizeof(PREFIX)], dh1[32], dh2[32], shared[32], key[16], nonce[12], pt[48];
	const mf_crypto_t *cr = &mf_app_hal(app)->crypto;
	uint8_t dev_pub[MF_P256_PUB];

	if (hl < o + MF_P256_PUB + plen + MF_HPKE_TAG) {
		return -EBADMSG;
	}
	memcpy(dev_pub, mf_app_sec(app)->dev_pub, MF_P256_PUB);
	memcpy(info, PREFIX, sizeof(PREFIX) - 1);
	info[sizeof(PREFIX) - 1] = (uint8_t)role;
	zassert_equal(psa_raw_key_agreement(PSA_ALG_ECDH, k->dh, hdr + o, MF_P256_PUB, dh1, 32, &got), PSA_SUCCESS);
	zassert_equal(psa_raw_key_agreement(PSA_ALG_ECDH, k->dh, dev_pub, MF_P256_PUB, dh2, 32, &got), PSA_SUCCESS);
	zassert_ok(mf_hpke_kem_shared(dh1, dh2, hdr + o, k->pub, dev_pub, shared));
	zassert_ok(mf_hpke_key_schedule(shared, info, sizeof(info), key, nonce));
	if (cr->gcm_open(cr->ctx, key, nonce, hdr, ctx, hdr + o + MF_P256_PUB, plen, hdr + o + MF_P256_PUB + plen, pt) != 0) {
		return -EBADMSG;
	}
	memcpy(kseg, pt, 16);
	if (role == 'S') {
		memcpy(kmac, pt + 16, 32);
	}
	return 0;
}

ZTEST(mf_app, test_20_a_sealed_segment_opens_for_the_server_and_the_phone_and_not_for_a_forger)
{
	static uint8_t bytes[65536], dec_mem[65536] __aligned(8);
	static int16_t pcm[MF_FRAME_SAMPLES];
	mf_seg_t segs[8];
	uint8_t kseg_s[16], kseg_v[16], kmac[32], fake[32];
	const mf_crypto_t *cr = &mf_app_hal(app)->crypto;
	OpusDecoder *dec = (OpusDecoder *)dec_mem;
	uint32_t pos = 0, packets = 0, blocks = 0, idx_expect = 0;
	bool last = false;
	double energy = 0;
	uint8_t hdr[MF_SEAL_HEADER_MAX];
	size_t hl = 0, il;
	uint8_t ids[1 + 31 + 8];
	int n;

	enroll_rig();
	send_signed("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2000\"}");
	drain();
	zassert_true(any_msg_has("\"state\":\"started\""), "a signed capture starts the microphone: %d messages, first %s", nmsgs, nmsgs ? msgs[0] : "-");
	run_ms(6000);
	send_signed("{\"cmd\":\"capture\",\"on\":false}");
	drain();
	zassert_false(mf_app_dev(app)->capture.active);

	n = segments_of(2000, segs, 8);
	zassert_true(n >= 1, "the meeting is in the ring");
	zassert_true(segs[0].flags & MF_SEGF_SEALED, "and it is sealed");
	zassert_ok(mf_store_verify(mf_app_store(app), segs[0].rec, segs[0].seq), "the hash covers the sealed bytes");
	zassert_true(segs[0].length_bytes <= sizeof(bytes));
	zassert_equal(mf_store_read(mf_app_store(app), segs[0].rec, segs[0].seq, 0, bytes, segs[0].length_bytes), (int)segs[0].length_bytes);

	/* record 0: the header. The server opens Kseg and Kmac, the phone opens Kseg, and they agree. */
	hl = (bytes[0] | (bytes[1] << 8));
	zassert_true(hl > 100 && hl <= MF_SEAL_HEADER_MAX);
	memcpy(hdr, bytes + MF_PACKET_HEADER, hl);
	zassert_mem_equal(hdr, "TZS1", 4);
	zassert_true(hdr[6] & MF_SEAL_F_VIEWER, "a paired phone gets its own wrap");
	zassert_ok(open_wrap(&srv, 'S', hdr, hl, kseg_s, kmac));
	zassert_ok(open_wrap(&phone, 'V', hdr, hl, kseg_v, fake));
	zassert_mem_equal(kseg_s, kseg_v, 16, "the phone holds the same segment key");
	pos = MF_PACKET_HEADER + hl;

	/* the ids that every block binds into its AAD */
	il = strlen(mf_app_dev(app)->cap.device_id);
	ids[0] = (uint8_t)il;
	memcpy(ids + 1, mf_app_dev(app)->cap.device_id, il);
	for (int i = 0; i < 4; i++) {
		ids[1 + il + i] = (uint8_t)(segs[0].rec >> (24 - 8 * i));
		ids[5 + il + i] = (uint8_t)(segs[0].seq >> (24 - 8 * i));
	}
	il += 9;

	zassert_equal(opus_decoder_init(dec, 16000, 1), OPUS_OK);
	while (pos < segs[0].length_bytes) {
		uint16_t len = (uint16_t)(bytes[pos] | (bytes[pos + 1] << 8));
		const uint8_t *rec = bytes + pos + MF_PACKET_HEADER;
		uint32_t w = ((uint32_t)rec[0] << 24) | ((uint32_t)rec[1] << 16) | ((uint32_t)rec[2] << 8) | rec[3];
		size_t ct_len = len - MF_SEAL_BLOCK_HEAD - MF_SEAL_BLOCK_TAIL;
		uint8_t aad[64], nonce[12] = {0}, mac[32], pt[MF_SEAL_BLOCK_PT];
		mf_hmac_t h;
		size_t o = 0;

		zassert_false(last, "nothing follows the final block");
		zassert_equal(w & 0x7fffffffu, idx_expect, "block numbers count up");
		last = (w & MF_SEAL_IDX_FINAL) != 0;
		memcpy(aad, ids, il);
		memcpy(aad + il, rec, MF_SEAL_BLOCK_HEAD);
		nonce[8] = rec[0] & 0x7f;
		nonce[9] = rec[1];
		nonce[10] = rec[2];
		nonce[11] = rec[3];
		mf_hmac_init(&h, kmac, 32);
		mf_hmac_update(&h, "TZM1", 4);
		mf_hmac_update(&h, aad, il + MF_SEAL_BLOCK_HEAD);
		mf_hmac_update(&h, rec + MF_SEAL_BLOCK_HEAD, ct_len + 16);
		mf_hmac_final(&h, mac);
		zassert_mem_equal(mac, rec + MF_SEAL_BLOCK_HEAD + ct_len + 16, 16, "block %u: the server's MAC holds", idx_expect);
		zassert_ok(cr->gcm_open(cr->ctx, kseg_v, nonce, aad, il + MF_SEAL_BLOCK_HEAD, rec + MF_SEAL_BLOCK_HEAD, ct_len,
					rec + MF_SEAL_BLOCK_HEAD + ct_len, pt), "block %u: the phone opens it", idx_expect);
		while (o + 2 <= ct_len) {
			uint16_t pl = (uint16_t)((pt[o] << 8) | pt[o + 1]);

			zassert_true(pl > 0 && o + 2 + pl <= ct_len);
			zassert_equal(opus_decode(dec, pt + o + 2, pl, pcm, MF_FRAME_SAMPLES, 0), MF_FRAME_SAMPLES);
			for (int i = 0; i < MF_FRAME_SAMPLES; i++) {
				energy += (double)pcm[i] * pcm[i];
			}
			o += 2 + pl;
			packets++;
		}
		zassert_equal(o, ct_len);
		pos += MF_PACKET_HEADER + len;
		idx_expect++;
		blocks++;
	}
	zassert_true(last, "the segment ends with the final block");
	zassert_true(blocks >= 2 && packets > 100, "%u blocks, %u packets", blocks, packets);
	zassert_equal(packets, segs[0].packets);
	zassert_true(energy / ((double)packets * MF_FRAME_SAMPLES) > 500.0 * 500.0, "what the phone plays is speech");
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_21_commands_without_the_right_signature_do_nothing)
{
	char env[700], bad[700];
	mf_seg_t before[8], after[8];
	int nb, na;

	enroll_rig();
	nb = mf_store_list(mf_app_store(app), before, 8);

	/* plain: the microphone does not start and the card is not touched */
	send_cmd("{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2100\"}");
	drain();
	zassert_true(any_msg_has("\"note\":\"unsigned\"") && any_msg_has("\"reason\":\"none\""), "refused, and says why: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active);
	send_cmd("{\"cmd\":\"format_card\",\"confirmed\":true}");
	drain();
	zassert_true(any_msg_has("\"cmd\":\"format_card\"") && any_msg_has("\"reason\":\"none\""), "a wipe needs the signature: first %s", nmsgs ? msgs[0] : "-");
	zassert_true(mf_app_store(app)->mounted);
	na = mf_store_list(mf_app_store(app), after, 8);
	zassert_equal(na, nb, "no segment was removed");
	send_cmd("{\"cmd\":\"unpair\",\"confirmed\":true}");
	drain();
	zassert_true(any_msg_has("\"cmd\":\"unpair\"") && any_msg_has("\"reason\":\"none\""));

	/* a bad signature: one character of the signature changed */
	sign_cmd(&srv, 's', ++ctr_s, T0, T0 + 3600, "{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2101\"}", bad, sizeof(bad));
	{
		char *p = strstr(bad, "\"sig\":\"") + 7;

		p[10] = p[10] == 'A' ? 'B' : 'A';
	}
	send_cmd(bad);
	drain();
	zassert_true(any_msg_has("\"reason\":\"signature\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active);

	/* signed by someone else */
	{
		tkey_t other;

		tkey_new(&other);
		sign_cmd(&other, 's', ++ctr_s, T0, T0 + 3600, "{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2102\"}", env, sizeof(env));
		send_cmd(env);
		drain();
		zassert_true(any_msg_has("\"reason\":\"signature\""));
		zassert_false(mf_app_dev(app)->capture.active);
	}

	/* the right signature runs it; the same bytes again are a replay and do nothing */
	ctr_s += 1;
	sign_cmd(&srv, 's', ctr_s, T0, T0 + 3600, "{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2103\"}", env, sizeof(env));
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"state\":\"started\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_true(mf_app_dev(app)->capture.active);
	send_signed("{\"cmd\":\"capture\",\"on\":false}");
	drain();
	zassert_false(mf_app_dev(app)->capture.active);
	send_cmd(env);                                             /* the recorded start, sent again */
	drain();
	zassert_true(any_msg_has("\"reason\":\"replay\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active, "a replay does not start the microphone");

	/* an old counter, below the last */
	sign_cmd(&srv, 's', 1, T0, T0 + 3600, "{\"cmd\":\"capture\",\"on\":false}", env, sizeof(env));
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"reason\":\"replay\""));

	/* expired: the recorder's own clock has run past exp */
	run_ms(3000);
	sign_cmd(&srv, 's', ++ctr_s, T0, T0 + 1, "{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2104\"}", env, sizeof(env));
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"reason\":\"expired\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active);

	/* the phone's key may only download and forget itself */
	sign_cmd(&phone, 'v', ++ctr_v, 0, 0, "{\"cmd\":\"capture\",\"max_s\":600,\"on\":true,\"recording_id\":\"r2105\"}", env, sizeof(env));
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"reason\":\"role\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_app_dev(app)->capture.active);
	sign_cmd(&phone, 'v', ++ctr_v, 0, 0, "{\"cmd\":\"format_card\",\"confirmed\":true}", env, sizeof(env));
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"reason\":\"role\""), "the phone cannot wipe");
	zassert_true(mf_app_store(app)->mounted);
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_22_forget_this_phone_and_unpair_are_signed_and_take_effect)
{
	char env[700];
	unsigned int unp;
	mf_sec_t *sec = mf_app_sec(app);

	enroll_rig();
	zassert_true(sec->has_viewer);
	unp = mf_sim_ble_unpairs();

	/* the phone asks to be forgotten, with its own signature */
	sign_cmd(&phone, 'v', ++ctr_v, 0, 0, "{\"cmd\":\"forget_phone\"}", env, sizeof(env));
	send_cmd(env);
	run_ms(1000);
	drain();
	zassert_true(any_msg_has("\"cmd\":\"forget_phone\"") && any_msg_has("\"note\":\"ack\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(sec->has_viewer, "the phone's key is gone, so new segments are not sealed to it");
	zassert_true(mf_sim_ble_unpairs() > unp, "and its bond with it");
	zassert_true(mf_sec_enrolled(sec), "the server is still the owner");

	/* the server unpairs the whole recorder; unsigned, it is refused */
	mf_sim_ble_connect("AA:BB:CC:DD:EE:22");
	run_ms(20);
	drain();
	unp = mf_sim_ble_unpairs();
	send_cmd("{\"cmd\":\"unpair\",\"confirmed\":true}");
	run_ms(1000);
	zassert_equal(mf_sim_ble_unpairs(), unp, "an unsigned unpair is refused");
	send_signed("{\"cmd\":\"unpair\",\"confirmed\":true}");
	run_ms(1000);
	zassert_true(mf_sim_ble_unpairs() > unp, "a signed one forgets every bond");

	/* the server sets a new phone key, and the counters survive a reboot (a replay after a restart is still a replay) */
	mf_sim_ble_disconnect();                              /* forgetting every bond drops the link: the server connects again */
	run_ms(50);
	mf_sim_ble_connect("AA:BB:CC:DD:EE:24");
	run_ms(20);
	drain();
	{
		char json[200], b64[100];

		mf_b64u_encode(phone.pub, MF_P256_PUB, b64, sizeof(b64));
		snprintf(json, sizeof(json), "{\"cmd\":\"set_viewer\",\"pub\":\"%s\"}", b64);
		send_signed(json);
		drain();
		zassert_true(sec->has_viewer, "a new phone key is taken from the server");
	}
	sign_cmd(&srv, 's', ctr_s, T0, T0 + 3600, "{\"cmd\":\"capture\",\"on\":false}", env, sizeof(env));      /* the counter just used */
	mf_sim_ble_disconnect();
	reboot();
	mf_sim_ble_connect("AA:BB:CC:DD:EE:23");
	run_ms(20);
	drain();
	zassert_true(mf_sec_enrolled(mf_app_sec(app)), "the keys survive a reboot");
	send_cmd(env);
	drain();
	zassert_true(any_msg_has("\"reason\":\"replay\""), "and so does the counter");
	mf_sim_ble_disconnect();
}

#include "test_update_doors.inc"
#include "test_update_gate.inc"
#include "test_watchdog.inc"
#include "test_safe.inc"
#include "test_voice_ask.inc"
