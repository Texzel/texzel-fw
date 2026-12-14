/*
 * Interface 3 on a board: a Bluetooth LE peripheral with one GATT service, the relay service.
 *
 *   command (write, write without response)  the relay writes commands and answers to the device
 *   event   (notify)                         the device sends its capability record, status, segment records and notifications
 *   data    (notify)                         the device sends the chunk frames of a segment read (core/mf_xfer.h), one per notification
 *
 * The UUIDs are final, core/mf_gatt.h. Messages are the JSON texts of core/mf_proto.h. A link carries at most MTU - 3 bytes at a time, so
 * every chunk is one flag byte plus payload: 0x00 more follows, 0x01 last. The port puts messages back together and hands whole ones to
 * the application. A data frame is never split: the relay asks for a chunk size that fits (the application clamps it to data_max).
 *
 * The advertising schedule belongs to the core. advertise(interval_ms) applies one interval and 0 turns the radio off. While a relay is
 * connected the controller does not advertise; the interval asked for is remembered and applied again on disconnect.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/atomic.h>

#ifdef CONFIG_ESP32_BT_CTLR_SLEEP_MODE_1
#include <esp_bt.h>

/* What the controller will really be configured with (BT_CONTROLLER_INIT_CONFIG_DEFAULT reads these two): modem sleep on, and the clock the
 * board's mf.conf chose. They are 0 and 0 when hal_espressif is not patched, which this turns into a compile error. */
BUILD_ASSERT(CONFIG_ESP32_BT_CTLR_SLEEP_MODE_EFF == 1, "controller sleep mode is 0: run tools/apply_esp_patches");
#if defined(CONFIG_ESP32_BT_CTLR_SLEEP_CLOCK_EXT_32K_XTAL)
BUILD_ASSERT(CONFIG_ESP32_BT_CTLR_SLEEP_CLOCK_EFF == 2, "controller sleep clock is not the 32 kHz crystal");
#elif defined(CONFIG_ESP32_BT_CTLR_SLEEP_CLOCK_RTC_SLOW)
BUILD_ASSERT(CONFIG_ESP32_BT_CTLR_SLEEP_CLOCK_EFF == 3, "controller sleep clock is not the internal RC");
#else
BUILD_ASSERT(CONFIG_ESP32_BT_CTLR_SLEEP_CLOCK_EFF == 1, "controller sleep clock is not the main crystal");
#endif
#endif

#include "mf_adv.h"
#include "mf_adv_keep.h"
#include "mf_perm_zephyr.h"
#include "mf_zephyr.h"

#ifdef CONFIG_BT_SETTINGS
#include <zephyr/settings/settings.h>
#endif

/* Every attribute below needs an authenticated LE Secure Connections key, and only a pairing the owner allowed by hand (core/mf_pair.h) makes
 * one. An image without the pairing code would have a recorder nobody can reach, so it does not build. */
BUILD_ASSERT(IS_ENABLED(CONFIG_MF_PAIRING), "the relay service needs CONFIG_MF_PAIRING");

LOG_MODULE_REGISTER(mf_ble, LOG_LEVEL_INF);

#define CHUNK_MORE 0x00
#define CHUNK_LAST 0x01

static struct bt_uuid_128 svc_uuid = BT_UUID_INIT_128(MF_SVC_UUID_VAL);
static struct bt_uuid_128 cmd_uuid = BT_UUID_INIT_128(MF_CMD_UUID_VAL);
static struct bt_uuid_128 evt_uuid = BT_UUID_INIT_128(MF_EVT_UUID_VAL);
static struct bt_uuid_128 data_uuid = BT_UUID_INIT_128(MF_DATA_UUID_VAL);

static struct {
	struct bt_conn *conn;
	bool notify_on;
	bool data_on;
	mf_adv_keep_t keep;                       /* what the core asked for, and when to start it again (core/mf_adv_keep.h) */
	struct k_work_delayable retry_work;       /* tries a start again while the stack has no room for it */
	bool pm_held;                            /* the light sleep lock is held for the radio (CONFIG_MF_PM_LOCK_RADIO) */
	uint8_t rx[MF_PORT_MSG_MAX];
	size_t rx_len;
	mf_port_ble_events_t ev;
	struct k_mutex lock;
	struct bt_conn *pair_conn;                /* the connection whose numeric comparison waits for the owner's press (under lock) */
} link;

static atomic_t pair_window_open;             /* core/mf_pair.h's window, mirrored for the Bluetooth thread */
static atomic_t bond_count;

/* The manufacturer data (core/mf_adv.h): company id 0xFFFF, layout version 1, holder, rank. 3 + 18 + 7 bytes fit the 31 of an advertisement. */
static uint8_t mfg_data[MF_ADV_MFG_LEN - 2] = {0xFF, 0xFF, 1, 0xFF, 0xFF};

static struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, MF_SVC_UUID_VAL),
	BT_DATA(BT_DATA_MANUFACTURER_DATA, mfg_data, sizeof(mfg_data)),
};

static const struct bt_data sd[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

void mf_port_ble_set_events(const mf_port_ble_events_t *ev)
{
	link.ev = *ev;
}

static ssize_t on_write(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf, uint16_t len, uint16_t offset,
			uint8_t flags)
{
	const uint8_t *p = buf;

	ARG_UNUSED(conn);
	ARG_UNUSED(attr);
	ARG_UNUSED(flags);
	if (offset != 0 || len < 1) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (link.rx_len + (len - 1) > sizeof(link.rx)) {
		link.rx_len = 0;                  /* too long for any message: drop it, the relay will resend */
		return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
	}
	memcpy(link.rx + link.rx_len, p + 1, len - 1);
	link.rx_len += len - 1;
	if (p[0] == CHUNK_LAST) {
		if (link.ev.received) {
			link.ev.received(link.rx, link.rx_len, link.ev.ctx);
		}
		link.rx_len = 0;
	}
	return len;
}

static void ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	link.notify_on = value == BT_GATT_CCC_NOTIFY;
}

static void data_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	link.data_on = value == BT_GATT_CCC_NOTIFY;
}

BT_GATT_SERVICE_DEFINE(mf_svc, BT_GATT_PRIMARY_SERVICE(&svc_uuid),
		       BT_GATT_CHARACTERISTIC(&cmd_uuid.uuid, BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP, MF_PERM_WRITE,
					      NULL, on_write, NULL),
		       BT_GATT_CHARACTERISTIC(&evt_uuid.uuid, BT_GATT_CHRC_NOTIFY, MF_PERM_NOTIFY_VALUE, NULL, NULL, NULL),
		       BT_GATT_CCC(ccc_changed, MF_PERM_CCC),
		       BT_GATT_CHARACTERISTIC(&data_uuid.uuid, BT_GATT_CHRC_NOTIFY, MF_PERM_NOTIFY_VALUE, NULL, NULL, NULL),
		       BT_GATT_CCC(data_ccc_changed, MF_PERM_CCC));

/* attrs: 0 service, 1 and 2 command declaration and value, 3 and 4 event declaration and value, 5 its CCC, 6 and 7 data declaration and
 * value, 8 its CCC */
#define TX_ATTR (&mf_svc.attrs[4])
#define DATA_ATTR (&mf_svc.attrs[7])

/* light sleep (PM state standby) must not start while the radio is advertising or connected. Espressif's controller takes its own
 * clock locks under ESP-IDF; under Zephyr nothing does it for it, and whether the radio survives light sleep is unmeasured, so the radio
 * holds the same lock the microphone does. The modem sleep inside the controller is not affected. With CONFIG_PM off this is empty.
 * Call with link.lock held. */
static void pm_update(void)
{
#ifdef CONFIG_MF_PM_LOCK_RADIO
	bool want = mf_adv_keep_running(&link.keep) || link.conn != NULL;

	if (want && !link.pm_held) {
		pm_policy_state_lock_get(PM_STATE_STANDBY, PM_ALL_SUBSTATES);
		link.pm_held = true;
	} else if (!want && link.pm_held) {
		pm_policy_state_lock_put(PM_STATE_STANDBY, PM_ALL_SUBSTATES);
		link.pm_held = false;
	}
#endif
}

/* antenna-enable-gpios in the board's /zephyr,user node, on a board with a switch in front of the antenna (the CV1) */
#define HAS_ANTENNA DT_NODE_HAS_PROP(DT_PATH(zephyr_user), antenna_enable_gpios)
#if HAS_ANTENNA
static const struct gpio_dt_spec antenna = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), antenna_enable_gpios);
#endif

#define ADV_RETRY_MS 100              /* how soon a start the stack refused for lack of room is tried again */

/* The stack side of core/mf_adv_keep.h. With CONFIG_BT_MAX_CONN=1 a start is refused with -ENOMEM from the disconnect until the host
 * releases the old connection (the `recycled` callback), so that is "busy", not a failure. */
static mf_adv_result_t adv_start(void *ctx, uint32_t interval_ms)
{
	/* Controller units are 0.625 ms; a range of 10% lets it land between other radio work. */
	uint16_t lo = (uint16_t)(interval_ms * 8 / 5);
	uint16_t hi = (uint16_t)(lo + lo / 10 + 1);
	struct bt_le_adv_param param = BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONN, lo < 32 ? 32 : lo, hi < 33 ? 33 : hi, NULL);
	int rc;

	ARG_UNUSED(ctx);
	rc = bt_le_adv_start(&param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
	if (rc == 0) {
		return MF_ADV_OK;
	}
	if (rc == -ENOMEM) {
		return MF_ADV_BUSY;
	}
	LOG_WRN("advertising start failed: %d", rc);
	return MF_ADV_FAILED;
}

static void adv_stop(void *ctx)
{
	ARG_UNUSED(ctx);
	(void)bt_le_adv_stop();
}

/* After any call into mf_adv_keep: the light sleep lock follows the radio, and a refused start gets its timer. Call with link.lock held. */
static void adv_settled(void)
{
	pm_update();
	if (mf_adv_keep_retry_pending(&link.keep)) {
		k_work_reschedule(&link.retry_work, K_MSEC(ADV_RETRY_MS));
	}
}

static void adv_retry(struct k_work *work)
{
	ARG_UNUSED(work);
	k_mutex_lock(&link.lock, K_FOREVER);
	mf_adv_keep_retry(&link.keep);
	adv_settled();
	k_mutex_unlock(&link.lock);
}

static int advertise(void *ctx, uint32_t interval_ms)
{
	int rc;

	ARG_UNUSED(ctx);
	k_mutex_lock(&link.lock, K_FOREVER);
	rc = mf_adv_keep_want(&link.keep, interval_ms);
	adv_settled();
	k_mutex_unlock(&link.lock);
	return rc;
}

/* The advertisement's manufacturer data changed (a memo closed, a relay took the device): put the new bytes in the data now, without
 * restarting the advertising when it is running. `adv` is the whole AD structure; the stack wants what follows its length and type bytes. */
static int set_mfg(void *ctx, const uint8_t *adv, size_t len)
{
	int rc = 0;

	ARG_UNUSED(ctx);
	if (len != MF_ADV_MFG_LEN) {
		return -EINVAL;
	}
	k_mutex_lock(&link.lock, K_FOREVER);
	if (memcmp(mfg_data, adv + 2, sizeof(mfg_data)) != 0) {
		memcpy(mfg_data, adv + 2, sizeof(mfg_data));
		if (mf_adv_keep_running(&link.keep)) {
			rc = bt_le_adv_update_data(ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
		}
	}
	k_mutex_unlock(&link.lock);
	return rc;
}

static int notify(void *ctx, const uint8_t *msg, size_t len)
{
	uint8_t chunk[MF_PORT_MSG_MAX];
	struct bt_conn *conn;
	size_t sent = 0;
	int rc = 0;

	ARG_UNUSED(ctx);
	if (len == 0 || len > MF_PORT_MSG_MAX) {
		return -EINVAL;
	}
	k_mutex_lock(&link.lock, K_FOREVER);
	conn = link.conn ? bt_conn_ref(link.conn) : NULL;
	k_mutex_unlock(&link.lock);
	if (!conn || !link.notify_on) {
		if (conn) {
			bt_conn_unref(conn);
		}
		return -ENOTCONN;
	}
	size_t room = bt_gatt_get_mtu(conn) - 3 - 1;

	while (sent < len && rc == 0) {
		size_t n = MIN(room, len - sent);

		chunk[0] = (sent + n == len) ? CHUNK_LAST : CHUNK_MORE;
		memcpy(chunk + 1, msg + sent, n);
		rc = bt_gatt_notify(conn, TX_ATTR, chunk, n + 1);
		if (rc == -ENOMEM) {          /* the stack's buffers are full: wait for the radio to drain them */
			k_sleep(K_MSEC(5));
			rc = 0;
			continue;
		}
		sent += n;
	}
	bt_conn_unref(conn);
	return rc;
}

/* The stack has put a frame on the air: there is room for the next one, so the application loop wakes to hand it over. */
static void data_sent(struct bt_conn *conn, void *user_data)
{
	ARG_UNUSED(conn);
	ARG_UNUSED(user_data);
	mf_port_wake(MF_WAKE_BLE);
}

/* One chunk frame, whole. The stack's buffers being full is not an error: the application keeps the frame and tries again on its next
 * pass (-ENOMEM), so a segment read never blocks the recorder. */
static int notify_data(void *ctx, const uint8_t *frame, size_t len)
{
	struct bt_conn *conn;
	int rc;

	ARG_UNUSED(ctx);
	k_mutex_lock(&link.lock, K_FOREVER);
	conn = link.conn ? bt_conn_ref(link.conn) : NULL;
	k_mutex_unlock(&link.lock);
	if (!conn || !link.data_on) {
		if (conn) {
			bt_conn_unref(conn);
		}
		return -ENOTCONN;
	}
	if (len == 0 || len > bt_gatt_get_mtu(conn) - 3) {
		bt_conn_unref(conn);
		return -EMSGSIZE;
	}
	struct bt_gatt_notify_params params = {.attr = DATA_ATTR, .data = frame, .len = (uint16_t)len, .func = data_sent};

	rc = bt_gatt_notify_cb(conn, &params);
	bt_conn_unref(conn);
	return rc;
}

static size_t data_max(void *ctx)
{
	struct bt_conn *conn;
	size_t room = 20;                          /* the default MTU of 23 minus the 3 byte header */

	ARG_UNUSED(ctx);
	k_mutex_lock(&link.lock, K_FOREVER);
	conn = link.conn ? bt_conn_ref(link.conn) : NULL;
	k_mutex_unlock(&link.lock);
	if (conn) {
		room = bt_gatt_get_mtu(conn) - 3;
		bt_conn_unref(conn);
	}
	return room;
}

static bool connected(void *ctx)
{
	ARG_UNUSED(ctx);
	return link.conn != NULL;
}

static void on_connected(struct bt_conn *conn, uint8_t err)
{
	char peer[BT_ADDR_LE_STR_LEN];

	if (err) {
		LOG_WRN("connection failed: %u", err);
		return;
	}
	k_mutex_lock(&link.lock, K_FOREVER);
	if (!link.conn) {
		link.conn = bt_conn_ref(conn);
		mf_adv_keep_connected(&link.keep);
		pm_update();
	}
	k_mutex_unlock(&link.lock);
	link.rx_len = 0;
	bt_addr_le_to_str(bt_conn_get_dst(conn), peer, sizeof(peer));
	/* Level 4: an authenticated LE Secure Connections key. A bonded relay gets it from its stored key; any other central is refused by
	 * pairing_accept unless the owner opened the window by hand. */
	bt_conn_set_security(conn, BT_SECURITY_L4);
	if (link.ev.connected) {
		link.ev.connected(peer, link.ev.ctx);
	}
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
	bool pair_lost = false;

	ARG_UNUSED(reason);
	k_mutex_lock(&link.lock, K_FOREVER);
	if (link.pair_conn == conn) {              /* the phone left while the owner's press was awaited: that pairing is over */
		bt_conn_unref(link.pair_conn);
		link.pair_conn = NULL;
		pair_lost = true;
	}
	if (link.conn == conn) {
		bt_conn_unref(link.conn);
		link.conn = NULL;
		link.notify_on = false;
		link.data_on = false;
		/* Not advertising here: the host still holds this connection, so the start would be refused. The `recycled` callback
		 * starts it, and the retry timer covers a callback that never comes. */
		mf_adv_keep_disconnected(&link.keep);
		adv_settled();
	}
	k_mutex_unlock(&link.lock);
	if (pair_lost && link.ev.pair_done) {
		link.ev.pair_done(false, link.ev.ctx);
	}
	if (link.ev.disconnected) {
		link.ev.disconnected(link.ev.ctx);
	}
}

/* The host has released the connection object: there is room to advertise again. */
static void on_recycled(void)
{
	k_mutex_lock(&link.lock, K_FOREVER);
	mf_adv_keep_recycled(&link.keep);
	adv_settled();
	k_mutex_unlock(&link.lock);
}

BT_CONN_CB_DEFINE(conn_cb) = {
	.connected = on_connected,
	.disconnected = on_disconnected,
	.recycled = on_recycled,
};

/* ---------------------------------------------------------------- pairing (core/mf_pair.h)
 *
 * The SMP method is LE Secure Connections numeric comparison, with this side claiming "display and yes or no". The recorder cannot show
 * the six digits, so it asks the owner for the "yes": one press of the button, answered through pair_decide. The phone shows the digits
 * (its own pairing prompt) and the owner presses only for the pairing they started. Why this method and not another:
 *   - Just Works (no input, no output) makes an unauthenticated key; with CONFIG_BT_SMP_SC_ONLY the stack refuses to make one at all.
 *   - Passkey entry would have the owner type six digits with one button, slow and error prone (plan D1). If a phone asks for it the
 *     recorder refuses: passkey_display below cancels, because the recorder cannot show a passkey.
 *   - Numeric comparison gives the stack an authenticated key (the MITM flag), which security level 4 and the attribute permissions of
 *     mf_perm_zephyr.h need. The comparison itself is only as good as the owner's look at the phone, so the window and the press carry
 *     the weight; the sealing of the audio and the signed commands are the end to end proof.
 * Bonds are kept in flash (CONFIG_BT_SETTINGS) and survive a reboot. Pairing is allowed only while the window is open. */

static void count_bond(const struct bt_bond_info *info, void *user_data)
{
	ARG_UNUSED(info);
	(*(int *)user_data)++;
}

static void bonds_refresh(void)
{
	int n = 0;

	bt_foreach_bond(BT_ID_DEFAULT, count_bond, &n);
	atomic_set(&bond_count, n);
}

static enum bt_security_err pairing_accept(struct bt_conn *conn, const struct bt_conn_pairing_feat *const feat)
{
	ARG_UNUSED(conn);
	ARG_UNUSED(feat);
	if (!atomic_get(&pair_window_open)) {
		LOG_WRN("pairing refused: the window is closed");
		return BT_SECURITY_ERR_PAIR_NOT_ALLOWED;
	}
	return BT_SECURITY_ERR_SUCCESS;
}

static void passkey_display(struct bt_conn *conn, unsigned int passkey)
{
	ARG_UNUSED(passkey);
	LOG_WRN("the phone asked for passkey entry: this recorder cannot show a passkey, pairing cancelled");
	(void)bt_conn_auth_cancel(conn);
}

static void passkey_confirm(struct bt_conn *conn, unsigned int passkey)
{
	ARG_UNUSED(passkey);                          /* the digits are never logged or kept */
	k_mutex_lock(&link.lock, K_FOREVER);
	if (link.pair_conn) {
		bt_conn_unref(link.pair_conn);
	}
	link.pair_conn = bt_conn_ref(conn);
	k_mutex_unlock(&link.lock);
	if (link.ev.pair_request) {
		link.ev.pair_request(link.ev.ctx);
	}
}

static void pair_cancel(struct bt_conn *conn)
{
	bool waited;

	ARG_UNUSED(conn);
	k_mutex_lock(&link.lock, K_FOREVER);
	waited = link.pair_conn != NULL;
	if (waited) {
		bt_conn_unref(link.pair_conn);
		link.pair_conn = NULL;
	}
	k_mutex_unlock(&link.lock);
	if (waited && link.ev.pair_done) {
		link.ev.pair_done(false, link.ev.ctx);
	}
}

static void pair_complete(struct bt_conn *conn, bool bonded)
{
	ARG_UNUSED(conn);
	bonds_refresh();
	if (link.ev.pair_done) {
		link.ev.pair_done(bonded, link.ev.ctx);
	}
}

static void pair_failed(struct bt_conn *conn, enum bt_security_err reason)
{
	ARG_UNUSED(conn);
	LOG_WRN("pairing failed: %d", (int)reason);
	if (link.ev.pair_done) {
		link.ev.pair_done(false, link.ev.ctx);
	}
}

static void bond_gone(uint8_t id, const bt_addr_le_t *peer)
{
	ARG_UNUSED(id);
	ARG_UNUSED(peer);
	bonds_refresh();
}

static const struct bt_conn_auth_cb auth_cb = {
	.pairing_accept = pairing_accept,
	.passkey_display = passkey_display,
	.passkey_confirm = passkey_confirm,
	.cancel = pair_cancel,
};

static struct bt_conn_auth_info_cb auth_info_cb = {
	.pairing_complete = pair_complete,
	.pairing_failed = pair_failed,
	.bond_deleted = bond_gone,
};

static void pair_window(void *ctx, bool open)
{
	ARG_UNUSED(ctx);
	atomic_set(&pair_window_open, open ? 1 : 0);
}

/* The owner's answer: the press accepts the code, a timeout cancels it. */
static void pair_decide(void *ctx, bool accept)
{
	struct bt_conn *conn;

	ARG_UNUSED(ctx);
	k_mutex_lock(&link.lock, K_FOREVER);
	conn = link.pair_conn;
	link.pair_conn = NULL;
	k_mutex_unlock(&link.lock);
	if (!conn) {
		return;
	}
	if (accept) {
		(void)bt_conn_auth_passkey_confirm(conn);
	} else {
		(void)bt_conn_auth_cancel(conn);
	}
	bt_conn_unref(conn);
}

static int unpair_all(void *ctx)
{
	struct bt_conn *conn;
	int rc = bt_unpair(BT_ID_DEFAULT, BT_ADDR_LE_ANY);

	ARG_UNUSED(ctx);
	bonds_refresh();
	k_mutex_lock(&link.lock, K_FOREVER);
	conn = link.conn ? bt_conn_ref(link.conn) : NULL;
	k_mutex_unlock(&link.lock);
	if (conn) {
		(void)bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);       /* the old link keeps no rights */
		bt_conn_unref(conn);
	}
	return rc;
}

static bool bonded(void *ctx)
{
	ARG_UNUSED(ctx);
	return atomic_get(&bond_count) > 0;
}

int mf_port_ble_init(mf_ble_t *b)
{
	int rc;

	const mf_adv_keep_ops_t keep_ops = {.start = adv_start, .stop = adv_stop};

	k_mutex_init(&link.lock);
	mf_adv_keep_init(&link.keep, &keep_ops);
	k_work_init_delayable(&link.retry_work, adv_retry);
	rc = bt_conn_auth_cb_register(&auth_cb);
	if (rc == 0) {
		rc = bt_conn_auth_info_cb_register(&auth_info_cb);
	}
	if (rc != 0) {
		LOG_ERR("pairing callbacks not registered: %d", rc);
		return rc;
	}
#if HAS_ANTENNA
	/* the switch between the radio and the antenna, before the radio starts (mf_port_power_off puts it back) */
	if (gpio_is_ready_dt(&antenna)) {
		(void)gpio_pin_configure_dt(&antenna, GPIO_OUTPUT_ACTIVE);
	}
#endif
	rc = bt_enable(NULL);
	if (rc != 0) {
		LOG_ERR("bt_enable failed: %d", rc);
		return rc;
	}
#ifdef CONFIG_BT_SETTINGS
	/* The bonds and the identity resolving key come back from flash here, after bt_enable and before the first advertisement. */
	rc = settings_subsys_init();
	if (rc == 0) {
		rc = settings_load();
	}
	if (rc != 0) {
		LOG_ERR("bonds not loaded: %d", rc);
		return rc;
	}
#endif
	bonds_refresh();
#ifdef CONFIG_ESP32_BT_CTLR_SLEEP_MODE_1
	/* The controller is enabled by now (the HCI driver does it in bt_enable). Modem sleep is a controller feature that stays off until
	 * asked; tools/apply_esp_patches makes the hal build it in at all (the build refuses an image without the patch). */
	rc = esp_bt_sleep_enable();
	if (rc != 0) {
		LOG_WRN("controller modem sleep not enabled: %d", rc);
	}
#endif
	b->ctx = NULL;
	b->advertise = advertise;
	b->set_mfg = set_mfg;
	b->notify = notify;
	b->notify_data = notify_data;
	b->data_max = data_max;
	b->connected = connected;
	b->pair_window = pair_window;
	b->pair_decide = pair_decide;
	b->unpair_all = unpair_all;
	b->bonded = bonded;
	return 0;
}
