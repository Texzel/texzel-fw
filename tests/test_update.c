/* when a recorder may open an update door (core/mf_update.h), the update_mode command, and its notes. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "mf_proto.h"
#include "mf_update.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

#define PARSE(s) mf_cmd_parse((s), (int)strlen(s), &c)

static mf_update_state_t good(void)
{
    mf_update_state_t s = {.recording = false, .battery_pct = 80, .charging = false, .usb_present = true, .usb_supported = true, .ble_supported = true, .have_hash = true};

    return s;
}

static void test_a_idle_recorder_with_a_good_cell_opens_both_doors(void)
{
    mf_update_state_t s = good();

    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_USB, &s));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_BLE, &s));
}

static void test_a_recording_recorder_refuses_both_doors(void)
{
    mf_update_state_t s = good();

    s.recording = true;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_RECORDING, mf_update_check(MF_UPDATE_USB, &s));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_RECORDING, mf_update_check(MF_UPDATE_BLE, &s));
}

static void test_a_low_or_unreadable_cell_is_refused_off_the_charger_and_allowed_on_it(void)
{
    mf_update_state_t s = good();

    s.battery_pct = MF_UPDATE_MIN_BATTERY_PCT - 1;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BATTERY, mf_update_check(MF_UPDATE_BLE, &s));
    s.battery_pct = MF_UPDATE_MIN_BATTERY_PCT;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_BLE, &s));
    s.battery_pct = -1;                                           /* a cell that cannot be read is no reason to trust it */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BATTERY, mf_update_check(MF_UPDATE_BLE, &s));
    s.charging = true;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_BLE, &s));
    s.battery_pct = 5;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_USB, &s));
}

static void test_the_usb_door_needs_the_cable_in_and_the_bootloader_to_have_it(void)
{
    mf_update_state_t s = good();

    s.usb_present = false;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_NO_USB, mf_update_check(MF_UPDATE_USB, &s));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_BLE, &s));      /* Bluetooth does not need the cable */
    s = good();
    s.usb_supported = false;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_UNSUPPORTED, mf_update_check(MF_UPDATE_USB, &s));
    s = good();
    s.ble_supported = false;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_UNSUPPORTED, mf_update_check(MF_UPDATE_BLE, &s));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_USB, &s));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_UNSUPPORTED, mf_update_check(MF_UPDATE_NONE, &s));
}

static void test_the_bluetooth_window_closes_by_itself_and_a_second_command_extends_it(void)
{
    mf_update_t u;

    mf_update_init(&u);
    TEST_ASSERT_FALSE(mf_update_ble_open(&u, 0));                                  /* closed at start */
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, mf_update_next_ms(&u, 0));
    mf_update_open_ble(&u, 1000);
    TEST_ASSERT_TRUE(mf_update_ble_open(&u, 1000));
    TEST_ASSERT_TRUE(mf_update_ble_open(&u, 1000 + MF_UPDATE_BLE_WINDOW_MS - 1));
    TEST_ASSERT_EQUAL_UINT32(1u, mf_update_next_ms(&u, 1000 + MF_UPDATE_BLE_WINDOW_MS - 1));
    mf_update_open_ble(&u, 1000 + MF_UPDATE_BLE_WINDOW_MS - 1);                    /* extended to a full window again */
    TEST_ASSERT_TRUE(mf_update_ble_open(&u, 1000 + MF_UPDATE_BLE_WINDOW_MS + 5));
    TEST_ASSERT_FALSE(mf_update_ble_open(&u, 1000 + 2u * MF_UPDATE_BLE_WINDOW_MS));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, mf_update_next_ms(&u, 2000000));          /* and it stays closed */
    TEST_ASSERT_FALSE(mf_update_ble_open(&u, 0));
}

static void test_the_door_can_be_closed_by_hand(void)
{
    mf_update_t u;

    mf_update_init(&u);
    mf_update_open_ble(&u, 0);
    mf_update_close_ble(&u);
    TEST_ASSERT_FALSE(mf_update_ble_open(&u, 1));
}

static void test_the_command_needs_the_owner_confirmation_and_a_known_door(void)
{
    mf_cmd_t c;
    static const char USB[] = "{\"cmd\":\"update_mode\",\"target\":\"usb\",\"confirmed\":true}";
    static const char BLE[] = "{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true}";

    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(USB, (int)strlen(USB), &c));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_UPDATE_MODE, c.kind);
    TEST_ASSERT_EQUAL_UINT8(MF_UPDATE_USB, c.update_target);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(BLE, (int)strlen(BLE), &c));
    TEST_ASSERT_EQUAL_UINT8(MF_UPDATE_BLE, c.update_target);
    TEST_ASSERT_EQUAL_STRING("update_mode", mf_cmd_name(MF_CMD_UPDATE_MODE));

    TEST_ASSERT_EQUAL_INT(-EINVAL, PARSE("{\"cmd\":\"update_mode\",\"target\":\"usb\"}"));                         /* no confirmation */
    TEST_ASSERT_EQUAL_INT(-EINVAL, PARSE("{\"cmd\":\"update_mode\",\"target\":\"usb\",\"confirmed\":false}"));    /* not confirmed */
    TEST_ASSERT_EQUAL_INT(-EINVAL, PARSE("{\"cmd\":\"update_mode\",\"confirmed\":true}"));                         /* no door named */
    TEST_ASSERT_EQUAL_INT(-EINVAL, PARSE("{\"cmd\":\"update_mode\",\"target\":\"uart\",\"confirmed\":true}"));    /* a door that does not exist */
    TEST_ASSERT_EQUAL_INT(-EINVAL, PARSE("{\"cmd\":\"update_mode\",\"target\":\"usbusbusbusb\",\"confirmed\":true}"));
}

static void test_the_notes_say_ack_or_the_reason(void)
{
    char buf[200];

    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_update_json(MF_UPDATE_USB, NULL, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"update_mode\",\"note\":\"ack\",\"target\":\"usb\"}", buf);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_update_json(MF_UPDATE_BLE, mf_update_reason(MF_UPDATE_E_RECORDING), buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"update_mode\",\"note\":\"refused\",\"reason\":\"recording\",\"target\":\"ble\"}", buf);
    TEST_ASSERT_EQUAL_STRING("battery", mf_update_reason(MF_UPDATE_E_BATTERY));
    TEST_ASSERT_EQUAL_STRING("no_usb", mf_update_reason(MF_UPDATE_E_NO_USB));
    TEST_ASSERT_EQUAL_STRING("unsupported", mf_update_reason(MF_UPDATE_E_UNSUPPORTED));
}

/* ---------------------------------------------------------------- the copy guard of a Standard CV1 and Clip */

static void test_the_copy_guard_needs_the_cable_and_a_cell_at_the_limit(void)
{
    mf_update_state_t s = good();

    s.copy_guard = true;
    s.battery_pct = MF_UPDATE_COPY_MIN_BATTERY_PCT;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_BLE, &s));          /* the cable is in and the cell is at the limit */
    s.usb_present = false;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_NEED_CABLE, mf_update_check(MF_UPDATE_BLE, &s));
    s.usb_present = true;
    s.battery_pct = MF_UPDATE_COPY_MIN_BATTERY_PCT - 1;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BATTERY, mf_update_check(MF_UPDATE_BLE, &s));
    s.battery_pct = -1;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BATTERY, mf_update_check(MF_UPDATE_BLE, &s));   /* a cell that cannot be read is no reason to risk a CV1 */
}

static void test_the_charger_does_not_excuse_a_low_cell_under_the_copy_guard(void)
{
    mf_update_state_t s = good();

    s.copy_guard = true;
    s.charging = true;                                            /* the cable is in and charging, but the cell is at 35 percent */
    s.battery_pct = 35;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BATTERY, mf_update_check(MF_UPDATE_BLE, &s));
    s.copy_guard = false;                                         /* without the guard (Secure) the charger does excuse it, as before */
    s.usb_present = false;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_check(MF_UPDATE_BLE, &s));
}

static void test_the_guard_does_not_change_the_other_refusals_and_comes_after_the_recording_one(void)
{
    mf_update_state_t s = good();

    s.copy_guard = true;
    s.usb_present = false;
    s.recording = true;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_RECORDING, mf_update_check(MF_UPDATE_BLE, &s));
    s.recording = false;
    s.ble_supported = false;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_UNSUPPORTED, mf_update_check(MF_UPDATE_BLE, &s));
}

static void test_the_copy_check_at_the_moment_of_the_command_gives_the_smp_codes(void)
{
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_copy_check(true, MF_UPDATE_COPY_MIN_BATTERY_PCT));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_copy_check(true, 100));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_NEED_CABLE, mf_update_copy_check(false, 100));          /* the cable pulled after the window opened */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_NEED_CABLE, mf_update_copy_check(false, 0));            /* no cable wins over a low cell: "Plug in the cable to update" */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BATTERY, mf_update_copy_check(true, MF_UPDATE_COPY_MIN_BATTERY_PCT - 1));
    TEST_ASSERT_EQUAL_INT(257, mf_update_copy_rc(MF_UPDATE_E_NEED_CABLE));
    TEST_ASSERT_EQUAL_INT(258, mf_update_copy_rc(MF_UPDATE_E_BATTERY));
    TEST_ASSERT_EQUAL_INT(0, mf_update_copy_rc(MF_UPDATE_OK));
    TEST_ASSERT_EQUAL_STRING("need_cable", mf_update_reason(MF_UPDATE_E_NEED_CABLE));
}

static void test_the_copy_limit_is_above_the_ordinary_one_and_the_charger_margin(void)
{
    TEST_ASSERT_GREATER_THAN_INT(MF_UPDATE_MIN_BATTERY_PCT, MF_UPDATE_COPY_MIN_BATTERY_PCT);
    TEST_ASSERT_EQUAL_INT(50, MF_UPDATE_COPY_MIN_BATTERY_PCT);                               /* docs/stock-bootloaders.md section 4a justifies this number */
}

/* ---------------------------------------------------------------- the version floor and the check of the first chunk */

static void header(uint8_t h[MF_IMG_HDR_LEN], uint8_t major, uint8_t minor, uint16_t rev)
{
    memset(h, 0, MF_IMG_HDR_LEN);
    h[0] = 0x3d;
    h[1] = 0xb8;
    h[2] = 0xf3;
    h[3] = 0x96;                                   /* IMAGE_MAGIC 0x96f3b83d, little endian */
    h[20] = major;
    h[21] = minor;
    h[22] = (uint8_t)rev;
    h[23] = (uint8_t)(rev >> 8);
}

static void test_a_version_parses_as_three_numbers_and_nothing_else(void)
{
    mf_ver_t v;

    TEST_ASSERT_TRUE(mf_ver_parse("4.0.0", &v));
    TEST_ASSERT_EQUAL_UINT16(4, v.major);
    TEST_ASSERT_TRUE(mf_ver_parse("12.34.65535", &v));
    TEST_ASSERT_EQUAL_UINT16(65535, v.revision);
    TEST_ASSERT_FALSE(mf_ver_parse("", &v));
    TEST_ASSERT_FALSE(mf_ver_parse("4.0", &v));
    TEST_ASSERT_FALSE(mf_ver_parse("4.0.0.1", &v));
    TEST_ASSERT_FALSE(mf_ver_parse("4.0.0-rc1", &v));
    TEST_ASSERT_FALSE(mf_ver_parse("4..0", &v));
    TEST_ASSERT_FALSE(mf_ver_parse("4.0.65536", &v));
    TEST_ASSERT_FALSE(mf_ver_parse("v4.0.0", &v));
    TEST_ASSERT_FALSE(mf_ver_parse(NULL, &v));
}

static void test_versions_compare_by_major_then_minor_then_revision(void)
{
    mf_ver_t a, b;

    mf_ver_parse("4.0.1", &a);
    mf_ver_parse("4.0.0", &b);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_ver_cmp(&a, &b));
    TEST_ASSERT_LESS_THAN_INT(0, mf_ver_cmp(&b, &a));
    mf_ver_parse("3.99.99", &a);
    TEST_ASSERT_LESS_THAN_INT(0, mf_ver_cmp(&a, &b));
    mf_ver_parse("4.1.0", &a);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_ver_cmp(&a, &b));
    mf_ver_parse("4.0.0", &a);
    TEST_ASSERT_EQUAL_INT(0, mf_ver_cmp(&a, &b));
}

static void test_the_first_chunk_of_an_upload_is_checked_against_the_minimum_the_floor_and_the_running_image(void)
{
    uint8_t h[MF_IMG_HDR_LEN];

    header(h, 4, 0, 1);
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_image_check(h, sizeof(h), "4.0.0", "", MF_UPDATE_MIN_VERSION));
    header(h, 4, 0, 0);
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_image_check(h, sizeof(h), "4.0.0", "", MF_UPDATE_MIN_VERSION));         /* the same version is a rebuild, not a downgrade */
    header(h, 3, 2, 0);
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_DOWNGRADE, mf_update_image_check(h, sizeof(h), "3.2.0", "", MF_UPDATE_MIN_VERSION));  /* below 4.0.0 even when it is the running version */
    header(h, 4, 0, 1);
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_DOWNGRADE, mf_update_image_check(h, sizeof(h), "4.0.2", "", MF_UPDATE_MIN_VERSION));  /* below the running image */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_DOWNGRADE, mf_update_image_check(h, sizeof(h), "4.0.0", "4.0.5", MF_UPDATE_MIN_VERSION));  /* below the newest kept */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_image_check(h, sizeof(h), "dev-build", "garbage", ""));                 /* an unparsable version or no minimum does not count */
}

static void test_a_first_chunk_that_is_not_an_image_header_is_refused(void)
{
    uint8_t h[MF_IMG_HDR_LEN];

    header(h, 9, 0, 0);
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BAD_IMAGE, mf_update_image_check(h, MF_IMG_HDR_LEN - 1, "4.0.0", "", MF_UPDATE_MIN_VERSION));
    h[0] ^= 1;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BAD_IMAGE, mf_update_image_check(h, sizeof(h), "4.0.0", "", MF_UPDATE_MIN_VERSION));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BAD_IMAGE, mf_update_image_check(NULL, 0, "4.0.0", "", MF_UPDATE_MIN_VERSION));
}

static void test_the_new_refusals_have_their_own_smp_codes_and_names(void)
{
    TEST_ASSERT_EQUAL_INT(259, mf_update_copy_rc(MF_UPDATE_E_DOWNGRADE));
    TEST_ASSERT_EQUAL_INT(260, mf_update_copy_rc(MF_UPDATE_E_BAD_IMAGE));
    TEST_ASSERT_EQUAL_STRING("downgrade", mf_update_reason(MF_UPDATE_E_DOWNGRADE));
    TEST_ASSERT_EQUAL_STRING("bad_image", mf_update_reason(MF_UPDATE_E_BAD_IMAGE));
    TEST_ASSERT_EQUAL_STRING("4.0.0", MF_UPDATE_MIN_VERSION);
}

/* ---------------------------------------------------------------- the in app update gate: the approved hash and the slot check */

#include "mf_sha256.h"

#define IMG_SIZE 1000u
#define TLV_SIZE 100u

/* A fake signed image in memory: header (version 4.0.1), a body of counted bytes, and a TLV block with its info header, then padding of 0xff as a real slot has. */
static uint8_t slot[4096];

static void make_image(uint8_t major, uint8_t minor, uint16_t rev)
{
    memset(slot, 0xff, sizeof(slot));
    header(slot, major, minor, rev);
    slot[8] = 0x00;
    slot[9] = 0x02;                                /* hdr_size 0x200 */
    slot[10] = slot[11] = 0;                       /* no protected TLV */
    slot[12] = (uint8_t)(IMG_SIZE & 0xff);
    slot[13] = (uint8_t)(IMG_SIZE >> 8);
    slot[14] = slot[15] = 0;
    for (unsigned i = MF_IMG_HDR_LEN; i < 0x200 + IMG_SIZE; i++) {
        slot[i] = (uint8_t)i;
    }
    slot[0x200 + IMG_SIZE] = 0x07;
    slot[0x200 + IMG_SIZE + 1] = 0x69;             /* TLV info magic 0x6907 */
    slot[0x200 + IMG_SIZE + 2] = (uint8_t)TLV_SIZE;
    slot[0x200 + IMG_SIZE + 3] = 0;
    for (unsigned i = 4; i < TLV_SIZE; i++) {
        slot[0x200 + IMG_SIZE + i] = (uint8_t)(i * 3);
    }
}

static int rd(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
    (void)ctx;
    if (off + len > sizeof(slot)) {
        return -1;
    }
    memcpy(buf, slot + off, len);
    return 0;
}

static void image_digest(uint8_t out[32])
{
    mf_sha256_t s;

    mf_sha256_init(&s);
    mf_sha256_update(&s, slot, 0x200 + IMG_SIZE + TLV_SIZE);
    mf_sha256_final(&s, out);
}

static void test_the_image_length_comes_from_the_header_and_the_tlv_block(void)
{
    uint32_t body = 0, tlv = 0;

    make_image(4, 0, 1);
    TEST_ASSERT_TRUE(mf_img_body_len(slot, MF_IMG_HDR_LEN, &body));
    TEST_ASSERT_EQUAL_UINT32(0x200 + IMG_SIZE, body);
    TEST_ASSERT_TRUE(mf_img_tlv_len(slot + body, 4, &tlv));
    TEST_ASSERT_EQUAL_UINT32(TLV_SIZE, tlv);
    TEST_ASSERT_FALSE(mf_img_tlv_len(slot, 4, &tlv));                       /* not a TLV info */
    slot[0] = 0;
    TEST_ASSERT_FALSE(mf_img_body_len(slot, MF_IMG_HDR_LEN, &body));         /* not a header */
}

static void test_the_slot_check_passes_only_the_approved_image(void)
{
    uint8_t good_sha[32], bad_sha[32];

    make_image(4, 0, 1);
    image_digest(good_sha);
    memcpy(bad_sha, good_sha, 32);
    bad_sha[31] ^= 1;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_slot_check(rd, NULL, sizeof(slot), good_sha, "4.0.0", "", MF_UPDATE_MIN_VERSION));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_HASH, mf_update_slot_check(rd, NULL, sizeof(slot), bad_sha, "4.0.0", "", MF_UPDATE_MIN_VERSION));
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_NO_HASH, mf_update_slot_check(rd, NULL, sizeof(slot), NULL, "4.0.0", "", MF_UPDATE_MIN_VERSION));
    slot[0x300] ^= 1;                                                        /* one changed byte of the code */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_HASH, mf_update_slot_check(rd, NULL, sizeof(slot), good_sha, "4.0.0", "", MF_UPDATE_MIN_VERSION));
    slot[0x300] ^= 1;
    slot[0x200 + IMG_SIZE + TLV_SIZE + 5] = 0;                               /* padding after the image does not count */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_slot_check(rd, NULL, sizeof(slot), good_sha, "4.0.0", "", MF_UPDATE_MIN_VERSION));
}

static void test_the_running_image_hash_is_the_hash_the_signed_command_carries(void)
{
    uint8_t want[32], got[32];

    make_image(4, 0, 1);
    image_digest(want);
    TEST_ASSERT_TRUE(mf_update_image_sha256(rd, NULL, sizeof(slot), got));
    TEST_ASSERT_EQUAL_MEMORY(want, got, 32);
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_OK, mf_update_slot_check(rd, NULL, sizeof(slot), got, "4.0.0", "", MF_UPDATE_MIN_VERSION));   /* the same bytes */
    slot[0] = 0;
    TEST_ASSERT_FALSE(mf_update_image_sha256(rd, NULL, sizeof(slot), got));                  /* no header: no hash to report */
}

static void test_the_slot_check_refuses_an_old_image_a_bad_header_and_an_image_that_does_not_fit(void)
{
    uint8_t sha[32];

    make_image(4, 0, 1);
    image_digest(sha);
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_DOWNGRADE, mf_update_slot_check(rd, NULL, sizeof(slot), sha, "4.0.0", "4.0.2", MF_UPDATE_MIN_VERSION));   /* the floor */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BAD_IMAGE, mf_update_slot_check(rd, NULL, 0x200 + IMG_SIZE + 10, sha, "4.0.0", "", MF_UPDATE_MIN_VERSION)); /* the TLV block does not fit */
    memset(slot, 0xff, sizeof(slot));                                        /* an empty slot */
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_BAD_IMAGE, mf_update_slot_check(rd, NULL, sizeof(slot), sha, "4.0.0", "", MF_UPDATE_MIN_VERSION));
}

static void test_the_command_carries_the_hash_and_an_optional_floor(void)
{
    mf_cmd_t c;
    static const char HEX[] = "00112233445566778899aabbccddeeff00112233445566778899AABBCCDDEEFF";
    char js[300];

    snprintf(js, sizeof(js), "{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"%s\",\"min_version\":\"4.0.3\"}", HEX);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(js, (int)strlen(js), &c));
    TEST_ASSERT_TRUE(c.update.has_sha);
    TEST_ASSERT_EQUAL_UINT8(0x00, c.update.sha[0]);
    TEST_ASSERT_EQUAL_UINT8(0xff, c.update.sha[31]);
    TEST_ASSERT_EQUAL_STRING("4.0.3", c.update.min_version);

    TEST_ASSERT_EQUAL_INT(0, PARSE("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true}"));          /* no hash: parsed, and then refused as no_hash */
    TEST_ASSERT_FALSE(c.update.has_sha);
    TEST_ASSERT_EQUAL_STRING("", c.update.min_version);
    TEST_ASSERT_EQUAL_INT(0, PARSE("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"sha256\":\"abc\"}"));
    TEST_ASSERT_FALSE(c.update.has_sha);
    TEST_ASSERT_EQUAL_INT(-EINVAL, PARSE("{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true,\"min_version\":\"banana\"}"));

    mf_update_state_t s = good();

    s.have_hash = false;
    TEST_ASSERT_EQUAL_INT(MF_UPDATE_E_NO_HASH, mf_update_check(MF_UPDATE_BLE, &s));
    TEST_ASSERT_EQUAL_STRING("no_hash", mf_update_reason(MF_UPDATE_E_NO_HASH));
    TEST_ASSERT_EQUAL_STRING("hash", mf_update_reason(MF_UPDATE_E_HASH));
    TEST_ASSERT_EQUAL_INT(261, mf_update_copy_rc(MF_UPDATE_E_HASH));
    TEST_ASSERT_EQUAL_INT(262, mf_update_copy_rc(MF_UPDATE_E_NO_HASH));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_image_length_comes_from_the_header_and_the_tlv_block);
    RUN_TEST(test_the_slot_check_passes_only_the_approved_image);
    RUN_TEST(test_the_running_image_hash_is_the_hash_the_signed_command_carries);
    RUN_TEST(test_the_slot_check_refuses_an_old_image_a_bad_header_and_an_image_that_does_not_fit);
    RUN_TEST(test_the_command_carries_the_hash_and_an_optional_floor);
    RUN_TEST(test_a_version_parses_as_three_numbers_and_nothing_else);
    RUN_TEST(test_versions_compare_by_major_then_minor_then_revision);
    RUN_TEST(test_the_first_chunk_of_an_upload_is_checked_against_the_minimum_the_floor_and_the_running_image);
    RUN_TEST(test_a_first_chunk_that_is_not_an_image_header_is_refused);
    RUN_TEST(test_the_new_refusals_have_their_own_smp_codes_and_names);
    RUN_TEST(test_the_copy_guard_needs_the_cable_and_a_cell_at_the_limit);
    RUN_TEST(test_the_charger_does_not_excuse_a_low_cell_under_the_copy_guard);
    RUN_TEST(test_the_guard_does_not_change_the_other_refusals_and_comes_after_the_recording_one);
    RUN_TEST(test_the_copy_check_at_the_moment_of_the_command_gives_the_smp_codes);
    RUN_TEST(test_the_copy_limit_is_above_the_ordinary_one_and_the_charger_margin);
    RUN_TEST(test_a_idle_recorder_with_a_good_cell_opens_both_doors);
    RUN_TEST(test_a_recording_recorder_refuses_both_doors);
    RUN_TEST(test_a_low_or_unreadable_cell_is_refused_off_the_charger_and_allowed_on_it);
    RUN_TEST(test_the_usb_door_needs_the_cable_in_and_the_bootloader_to_have_it);
    RUN_TEST(test_the_bluetooth_window_closes_by_itself_and_a_second_command_extends_it);
    RUN_TEST(test_the_door_can_be_closed_by_hand);
    RUN_TEST(test_the_command_needs_the_owner_confirmation_and_a_known_door);
    RUN_TEST(test_the_notes_say_ack_or_the_reason);
    return UNITY_END();
}
