/* The version floor, the update record and the in app update gate (core/mf_floor.h, core/mf_update.h, docs/ota-ble.md). Included at the end of test_app.c, so it shares the rig
 * and the helpers of test_update_doors.inc (run_until, TEST_SHA). The stand in of the board port (ports/zephyr/sim/mf_sim_board.c) makes the same decisions as the real port. */

#include "mf_floor.h"

static bool floor_record(mf_floor_rec_t *out)
{
	const mf_kv_t *kv = &mf_app_hal(app)->boot.kv;
	uint8_t blob[MF_FLOOR_REC_LEN + 4];
	int n;

	if (!kv->read) {
		return false;
	}
	n = kv->read(kv->ctx, blob, sizeof(blob));
	return n > 0 && mf_floor_rec_decode(blob, (size_t)n, out);
}

static void floor_record_set(const char *version, const char *floor)
{
	const mf_kv_t *kv = &mf_app_hal(app)->boot.kv;
	mf_floor_rec_t r = {0};
	uint8_t blob[MF_FLOOR_REC_LEN];

	snprintf(r.version, sizeof(r.version), "%s", version);
	snprintf(r.floor, sizeof(r.floor), "%s", floor);
	zassert_equal(mf_floor_rec_encode(&r, blob), MF_FLOOR_REC_LEN);
	zassert_ok(kv->write(kv->ctx, blob, sizeof(blob)));
}

/* The next start, with a relay connected as soon as it is up. */
static void boot_rig(bool relay)
{
	mf_sim_ble_disconnect();
	reboot();
	if (relay) {
		mf_sim_ble_connect("AA:BB:CC:DD:EE:30");
	}
	run_ms(20);
	drain();
}

static void boot_clean(void)
{
	const mf_kv_t *kv = &mf_app_hal(app)->boot.kv;

	mf_sim_ble_disconnect();
	if (kv->erase) {
		(void)kv->erase(kv->ctx);
	}
}

/* A signed MCUboot header of version major.minor.rev, a body, and the TLV block, in the stand in second slot. Returns the SHA-256 of the image in `sha`. */
static void gate_image(uint8_t major, uint8_t minor, uint8_t sha[32])
{
	static uint8_t img[2048];
	mf_sha256_t s;

	memset(img, 0xff, sizeof(img));
	memset(img, 0, 32);
	img[0] = 0x3d;
	img[1] = 0xb8;
	img[2] = 0xf3;
	img[3] = 0x96;
	img[8] = 0x00;
	img[9] = 0x02;                                  /* header size 0x200 */
	img[12] = 0xe8;
	img[13] = 0x03;                                 /* image size 1000 */
	img[20] = major;
	img[21] = minor;
	for (unsigned int i = 0x200; i < 0x200 + 1000; i++) {
		img[i] = (uint8_t)(i * 7);
	}
	img[0x200 + 1000] = 0x07;
	img[0x200 + 1001] = 0x69;
	img[0x200 + 1002] = 100;
	img[0x200 + 1003] = 0;
	mf_sha256_init(&s);
	mf_sha256_update(&s, img, 0x200 + 1000 + 100);
	mf_sha256_final(&s, sha);
	mf_sim_update_slot(img, sizeof(img));
}

static void sha_hex(const uint8_t sha[32], char out[65])
{
	for (int i = 0; i < 32; i++) {
		snprintf(out + 2 * i, 3, "%02x", sha[i]);
	}
}

ZTEST(mf_app, test_25_the_version_floor_rises_after_a_minute_and_the_record_says_kept)
{
	mf_floor_rec_t rec;

	boot_clean();
	boot_rig(true);
	zassert_false(any_msg_has("\"update\""), "no record: nothing to say about an update");
	zassert_true(any_msg_has("\"fw_floor\":\"" CONFIG_MF_UPDATE_MIN_VERSION "\""), "the floor is the minimum until a record says more: first %s", nmsgs ? msgs[0] : "-");
	zassert_true(any_msg_has("\"image_sha256\":\"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f\""), "the capability record names the running image: first %s", nmsgs ? msgs[0] : "-");
	zassert_true(any_msg_has("\"profile\":\"test/sim\",\"profile_hash\":\"a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf\",\"protocol\":1"), "the profile id and hash: first %s", nmsgs ? msgs[0] : "-");
	zassert_true(any_msg_has("\"clusters\":{\"runtime\":{\"free_app\":0,\"rev\":0}}"), "the live values: first %s", nmsgs ? msgs[0] : "-");
	zassert_false(floor_record(&rec), "nothing is written at once");

	run_until(MF_FLOOR_RAISE_MS - 5000);
	zassert_false(floor_record(&rec), "not before the image has run for a minute");
	drain();
	run_until(10000);
	zassert_true(floor_record(&rec), "after the minute the record is written");
	zassert_equal(strcmp(rec.version, CONFIG_MF_FW_VERSION), 0);
	zassert_equal(strcmp(rec.floor, CONFIG_MF_FW_VERSION), 0, "this image's version is the floor now");
	zassert_equal(strcmp(mf_sim_update_floor(), CONFIG_MF_FW_VERSION), 0, "the port has it too");
	drain();
	zassert_true(any_msg_has("\"update\":{\"state\":\"kept\",\"version\":\"" CONFIG_MF_FW_VERSION "\"}"), "the connected relay hears it");

	/* the next start reports the same, from the record */
	boot_rig(true);
	zassert_true(any_msg_has("\"update\":{\"state\":\"kept\",\"version\":\"" CONFIG_MF_FW_VERSION "\"}"), "first %s", nmsgs ? msgs[0] : "-");
	boot_clean();
}

ZTEST(mf_app, test_26_an_old_record_does_not_lower_the_floor_and_a_signed_min_version_raises_it)
{
	mf_floor_rec_t rec;

	floor_record_set("4.0.0", "4.7.0");
	boot_rig(true);
	zassert_true(any_msg_has("\"fw_floor\":\"4.7.0\""), "the floor of the record is the floor: first %s", nmsgs ? msgs[0] : "-");
	zassert_equal(strcmp(mf_sim_update_floor(), "4.7.0"), 0);
	run_until(MF_FLOOR_RAISE_MS + 1000);
	zassert_true(floor_record(&rec));
	zassert_equal(strcmp(rec.floor, "4.7.0"), 0, "the running version is below the floor and does not lower it");

	enroll_rig();
	mf_sim_audio_quiet(true);
	mf_sim_update_set_cable(true);
	mf_sim_power_set(95, false);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"min_version\":\"4.9.1\",\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"update_mode\",\"note\":\"ack\",\"target\":\"ble\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_equal(strcmp(mf_sim_update_floor(), "4.9.1"), 0, "the signed floor is in the port at once");
	zassert_true(floor_record(&rec) && strcmp(rec.floor, "4.9.1") == 0, "and kept across a restart");
	run_until(MF_UPDATE_BLE_WINDOW_MS + 5000);

	/* a floor below the one kept changes nothing */
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"min_version\":\"4.0.5\",\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_equal(strcmp(mf_sim_update_floor(), "4.9.1"), 0);
	run_until(MF_UPDATE_BLE_WINDOW_MS + 5000);
	mf_sim_audio_quiet(false);
	boot_clean();
}

ZTEST(mf_app, test_27_the_gate_refuses_a_command_with_no_hash_and_a_slot_that_is_not_the_approved_image)
{
	uint8_t sha[32], other[32];
	char hex[65], cmd[300];

	mf_sim_update_set_guard(true);
	enroll_rig();
	mf_sim_audio_quiet(true);
	mf_sim_update_set_cable(true);
	mf_sim_power_set(95, false);

	/* no hash: refused, and no door opens */
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true}");
	drain();
	zassert_true(any_msg_has("\"note\":\"refused\"") && any_msg_has("\"reason\":\"no_hash\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_ble_open());
	zassert_false(mf_sim_update_approved());

	/* an image with the hash that the server approved */
	gate_image(9, 9, sha);
	sha_hex(sha, hex);
	snprintf(cmd, sizeof(cmd), "{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"%s\"}", hex);
	send_signed(cmd);
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"update_mode\",\"note\":\"ack\",\"target\":\"ble\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_true(mf_sim_update_ble_open());
	zassert_true(mf_sim_update_approved());
	zassert_equal(mf_sim_update_state_write(), 0, "the slot holds the approved image: the copy may start");

	/* another image in the slot (a changed byte): refused */
	gate_image(9, 9, other);
	{
		static uint8_t img[2048];

		memset(img, 0xff, sizeof(img));
		mf_sim_update_slot(img, sizeof(img));                       /* an empty slot */
		zassert_equal(mf_sim_update_state_write(), MF_UPDATE_E_BAD_IMAGE_RC);
	}
	gate_image(9, 8, other);                                        /* a different image, a valid one */
	zassert_true(memcmp(sha, other, 32) != 0);
	zassert_equal(mf_sim_update_state_write(), MF_UPDATE_E_HASH_RC, "an image that was not approved is refused");

	/* the cable is pulled: the copy guard comes first */
	gate_image(9, 9, sha);
	mf_sim_update_set_cable(false);
	zassert_equal(mf_sim_update_state_write(), MF_UPDATE_E_NEED_CABLE_RC);
	mf_sim_update_set_cable(true);
	zassert_equal(mf_sim_update_state_write(), 0);

	/* the approval ends with the window */
	run_until(MF_UPDATE_BLE_WINDOW_MS + 5000);
	zassert_false(mf_sim_update_ble_open());
	zassert_false(mf_sim_update_approved());
	zassert_equal(mf_sim_update_state_write(), MF_UPDATE_E_NO_HASH_RC);
	mf_sim_update_set_guard(false);
	mf_sim_audio_quiet(false);
	mf_sim_ble_disconnect();
}

ZTEST(mf_app, test_28_the_copy_guard_needs_the_cable_and_a_cell_above_the_limit_for_an_update)
{
	mf_sim_update_set_guard(true);
	enroll_rig();
	mf_sim_audio_quiet(true);
	mf_sim_update_set_cable(true);

	/* no cable: refused, whatever the cell. The code is the one the server shows as "Plug in the cable to update" */
	mf_sim_update_set_cable(false);
	mf_sim_power_set(95, false);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("\"note\":\"refused\"") && any_msg_has("\"reason\":\"need_cable\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_ble_open());

	/* the cable is in and charging, but the cell is low: the charger does not excuse it */
	mf_sim_update_set_cable(true);
	mf_sim_power_set(MF_UPDATE_COPY_MIN_BATTERY_PCT - 1, true);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("\"note\":\"refused\"") && any_msg_has("\"reason\":\"battery\""), "first %s", nmsgs ? msgs[0] : "-");
	zassert_false(mf_sim_update_ble_open());

	/* the cable is in and the cell is at the limit: the door opens, and the port is told the cell is fine */
	mf_sim_power_set(MF_UPDATE_COPY_MIN_BATTERY_PCT, true);
	send_signed("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"" TEST_SHA "\"}");
	drain();
	zassert_true(any_msg_has("{\"cmd\":\"update_mode\",\"note\":\"ack\",\"target\":\"ble\"}"), "first %s", nmsgs ? msgs[0] : "-");
	zassert_true(mf_sim_update_ble_open());
	zassert_true(mf_sim_update_guard_battery_ok());

	/* the cell falls while the window is open: the port is told within a second or two, and refuses the copy from then on */
	mf_sim_power_set(MF_UPDATE_COPY_MIN_BATTERY_PCT - 10, true);
	run_until(2500);
	zassert_false(mf_sim_update_guard_battery_ok(), "the port holds back the copy when the cell is low");
	mf_sim_power_set(80, true);
	run_until(2500);
	zassert_true(mf_sim_update_guard_battery_ok());

	run_until(MF_UPDATE_BLE_WINDOW_MS + 5000);
	zassert_false(mf_sim_update_ble_open());
	mf_sim_update_set_guard(false);
	mf_sim_audio_quiet(false);
	mf_sim_ble_disconnect();
}
