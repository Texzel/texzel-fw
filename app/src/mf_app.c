#include "mf_app.h"
#include "mf_motion.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include "mf_app_diag.h"
#include "mf_auth.h"
#include "mf_battery_guard.h"
#include "mf_crc32.h"
#include "mf_diag.h"
#include "mf_micsleep.h"
#include "mf_pair.h"
#include "mf_poweroff.h"
#include "mf_safe.h"
#include "mf_sec.h"
#include "mf_floor.h"
#include "mf_update.h"
#include "mf_watchdog.h"
#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_app, LOG_LEVEL_INF);

#ifdef CONFIG_MF_WDT_TIMEOUT_MS
#define WD_TIMEOUT_MS CONFIG_MF_WDT_TIMEOUT_MS
#else
#define WD_TIMEOUT_MS MF_WD_TIMEOUT_MS
#endif

#define FRAMES_PER_POLL 8              /* a stall of up to 160 ms catches up in one pass without starving the rest */
#define CARD_POLL_MS 2000u             /* also the longest the loop sleeps: the watchdog supervisor (core/mf_watchdog.h) counts on a check in at least this often */
_Static_assert(2u * CARD_POLL_MS < MF_WD_STALE_MS, "the loop must check in much more often than the supervisor's stale time");
#define POWER_POLL_MS 60000u
#define ADV_LOOKAHEAD_S 64u            /* how far ahead the advertising schedule is searched for its next change */
#define FRAME_RETRY_MS 20u             /* a segment frame the link refused is offered again at the latest then */
#define JSON_MAX 1024
#define POWER_OFF_GRACE_MS 500u        /* after the acknowledgement of a power_off command: time for it to go out before the radio stops */
#define POWER_OFF_LOOK_MS 10u          /* how often the button is looked at while a power off waits for it to be released */

enum { F_CONNECT, F_DISCONNECT, F_PAIR_REQUEST, F_PAIR_OK, F_PAIR_FAIL };

struct inbox_msg {
	uint16_t len;
	uint8_t data[MF_PORT_MSG_MAX];
};

struct mf_app {
	mf_hal_t hal;
	mf_storage_t view;                 /* the card as the ring sees it */
	mf_app_diag_t diag;                /* the logging mode */
	mf_capability_t cap;
	mf_store_t store;
	mf_dev_t dev;
	mf_rec_t rec;
	uint8_t preroll[CONFIG_MF_PREROLL_BYTES];
	mf_mount_t mount;
	uint32_t frames;
	uint32_t events;
	atomic_t flags;
	char peer[MF_RELAY_ID];
	int64_t adv_ms;                    /* last interval handed to the radio, -1 before the first */
	uint64_t adv_until;                /* the schedule is known not to change before this time; 0 when it must be looked at again */
	mf_wake_stats_t wake;
	uint64_t t_card, t_power;
	uint64_t t_mfg;                    /* when the advertisement's manufacturer data was last worked out */
	bool mfg_dirty;                    /* a memo, a connection or a command changed what it says */
	uint8_t mfg[MF_ADV_MFG_LEN];       /* what the radio was last given; mfg_set is false before the first */
	bool mfg_set;
	mf_motion_t motion;                /* movement held for a few seconds after the sensor's wake up event */
	bool charging;
	bool po_wanted;                    /* a relay asked for a power off */
	bool po_started;                   /* the recorder is stopped and the ring saved: only the button is waited for now */
	uint64_t po_at;                    /* when the acknowledgement has had time to leave */
	mf_poweroff_t po;                  /* waiting for the button to be released before the wake is armed */
	mf_battery_guard_t batt;           /* readings of the cell in a row below the limit */
	mf_pair_t pair;                    /* the pairing window and the owner's gestures (core/mf_pair.h) */
	mf_sec_t sec;                      /* the recorder's keys and the check of signed commands (core/mf_sec.h, core/mf_auth.h) */
	uint64_t enroll_until;             /* an enrolled recorder may be enrolled again until then: from the 5 s hold, long enough to pair and send the keys */
	mf_update_t upd;                   /* the update window, Bluetooth or USB (core/mf_update.h) */
	uint8_t upd_door;                  /* the door that the window opened (mf_update_target_t), so that the same one is closed */
	uint64_t upd_guard_at;             /* the copy guard looks at the cell again then */
	mf_floor_rec_t floor;              /* the update record: the version floor (core/mf_floor.h) */
	bool floor_have;                   /* a record is stored */
	bool floor_done;                   /* this image's version has become the floor */
	uint64_t floor_at;                 /* when it does */
	mf_wd_t wd;                        /* the watchdog supervisor's view of the loops (core/mf_watchdog.h) */
	mf_boot_reason_t boot_why;         /* why the chip started this time */
	mf_safe_boot_t safe;               /* how this start was decided after the crashes before it: full, degraded or safe (core/mf_safe.h) */
	uint32_t image;                    /* the id of this image, the key of the crash note */
	uint64_t boot_ms;                  /* the clock when this start began: the good start and the retry count from here */
	mf_crash_t wd_before;              /* the record before the watchdog supervisor announced a stall */
	uint8_t faults;                    /* MF_FAULT_*: parts that did not start. The recorder goes on without them and says so in the capability record */
	bool good_done;                    /* this run has been a good start (the count of crashes is cleared) */
	bool long_done;                    /* this run has been a long good run (the crashes in a row are cleared) */
	bool restarting;                   /* a restart for a full start has been asked for */
	uint64_t blink_at;                 /* the next light signal of a safe or degraded start */
	uint64_t busy_at;                  /* the last moment (since the start began) that the recorder was not idle: the retry counts its quiet time from here */
	bool wd_on;                        /* the hardware watchdog runs */
	bool ble_ok;                       /* the radio took an advertising interval at least once */
	bool mic_seen;                     /* the microphone delivered a frame, card or no card */
	bool ms_on;                        /* the microphone may sleep (the port has the hooks and the image has CONFIG_MF_MIC_SLEEP) */
	mf_ms_t ms;                        /* when it sleeps and wakes (core/mf_micsleep.h) */
	bool unpair_wanted;               /* a signed unpair or forget_phone: the bonds go once the answer has left */
	uint64_t unpair_at;
	bool pair_window_sent;             /* what the port was last told about the window */
	bool bond_seen;                    /* whether the port held a bond when the advertisement was last made */
	char json[JSON_MAX];
	char cap_json[MF_CAP_JSON_MAX];    /* the capability record, with the health entry when there is one, is up to 1260 bytes (tests/test_safe.c) */
	mf_seg_t offer[MF_DEV_PULL];
	mf_cmd_t cmd;
	uint8_t frame[MF_XFER_FRAME_MAX];  /* the chunk frame of a segment read that the link has not taken yet */
	int frame_len;
};

K_MSGQ_DEFINE(inbox, sizeof(struct inbox_msg), 2, 4);

#ifdef CONFIG_MF_ENROLL_SERIAL
K_MSGQ_DEFINE(enroll_q, sizeof(struct inbox_msg), 2, 4);          /* the lines of the serial console, taken by the loop that owns the keys */
#endif

static struct mf_app app;

mf_app_t *mf_app_get(void)
{
	return &app;
}

/* The ring sees the card without the window at its end that the diagnostics log is saved in (mf_app_diag.h). */
static uint64_t view_count(void *ctx)
{
	const mf_storage_t *raw = ctx;
	uint64_t n = raw->sector_count(raw->ctx);

	return n > 4u * MF_DIAG_WINDOW_SECTORS ? n - MF_DIAG_WINDOW_SECTORS : n;
}

static int view_read(void *ctx, uint64_t sector, void *buf, uint32_t sectors)
{
	const mf_storage_t *raw = ctx;

	return raw->read(raw->ctx, sector, buf, sectors);
}

static int view_write(void *ctx, uint64_t sector, const void *buf, uint32_t sectors)
{
	const mf_storage_t *raw = ctx;

	return raw->write(raw->ctx, sector, buf, sectors);
}

static int view_sync(void *ctx)
{
	const mf_storage_t *raw = ctx;

	return raw->sync(raw->ctx);
}

static int view_present(void *ctx)
{
	const mf_storage_t *raw = ctx;

	return raw->present(raw->ctx);
}

static int view_power(void *ctx, bool on)
{
	const mf_storage_t *raw = ctx;

	return raw->power(raw->ctx, on);
}

mf_app_diag_t *mf_app_diag(mf_app_t *a)
{
	return &a->diag;
}

const mf_hal_t *mf_app_hal(const mf_app_t *a)
{
	return &a->hal;
}

mf_store_t *mf_app_store(mf_app_t *a)
{
	return &a->store;
}

struct mf_sec *mf_app_sec(mf_app_t *a)
{
	return &a->sec;
}

mf_dev_t *mf_app_dev(mf_app_t *a)
{
	return &a->dev;
}

mf_mount_t mf_app_mount_result(const mf_app_t *a)
{
	return a->mount;
}

uint32_t mf_app_frames(const mf_app_t *a)
{
	return a->frames;
}

uint32_t mf_app_events(mf_app_t *a)
{
	uint32_t ev = a->events;

	a->events = 0;
	return ev;
}

/* ---------------------------------------------------------------- the relay link (called from the Bluetooth thread) */

static void on_connected(const char *peer, void *ctx)
{
	mf_app_t *a = ctx;

	strncpy(a->peer, peer, sizeof(a->peer) - 1);          /* the address is the relay's id until the relay says another */
	a->peer[sizeof(a->peer) - 1] = '\0';
	atomic_set_bit(&a->flags, F_CONNECT);
	mf_port_wake(MF_WAKE_BLE);
}

static void on_disconnected(void *ctx)
{
	mf_app_t *a = ctx;

	atomic_set_bit(&a->flags, F_DISCONNECT);
	mf_port_wake(MF_WAKE_BLE);
}

static void on_pair_request(void *ctx)
{
	mf_app_t *a = ctx;

	atomic_set_bit(&a->flags, F_PAIR_REQUEST);
	mf_port_wake(MF_WAKE_BLE);
}

static void on_pair_done(bool ok, void *ctx)
{
	mf_app_t *a = ctx;

	atomic_set_bit(&a->flags, ok ? F_PAIR_OK : F_PAIR_FAIL);
	mf_port_wake(MF_WAKE_BLE);
}

static void on_received(const uint8_t *msg, size_t len, void *ctx)
{
	struct inbox_msg m;

	ARG_UNUSED(ctx);
	if (len == 0 || len > sizeof(m.data)) {
		return;
	}
	m.len = (uint16_t)len;
	memcpy(m.data, msg, len);
	if (k_msgq_put(&inbox, &m, K_NO_WAIT) != 0) {
		LOG_WRN("relay message dropped: the inbox is full");     /* the relay resends what it was not answered for */
	}
	mf_port_wake(MF_WAKE_BLE);
}

#ifdef CONFIG_MF_ENROLL_SERIAL
static void on_enroll_line(const char *line, size_t len, void *ctx)
{
	struct inbox_msg m;

	ARG_UNUSED(ctx);
	if (len == 0 || len > sizeof(m.data)) {
		return;
	}
	m.len = (uint16_t)len;
	memcpy(m.data, line, len);
	if (k_msgq_put(&enroll_q, &m, K_NO_WAIT) == 0) {
		mf_port_wake(MF_WAKE_BLE);
	}
}
#endif

/* ---------------------------------------------------------------- start up */

static void device_id(mf_capability_t *cap)
{
	uint8_t id[8] = {0};
	char hex[17] = "0000000000000000";

	if (hwinfo_get_device_id(id, sizeof(id)) > 0) {
		for (size_t i = 0; i < sizeof(id); i++) {
			snprintf(hex + 2 * i, 3, "%02x", id[i]);
		}
	}
	snprintf(cap->device_id, sizeof(cap->device_id), "%s-%s", CONFIG_MF_DEVICE_NAME, hex);
	snprintf(cap->fw_version, sizeof(cap->fw_version), "%s", CONFIG_MF_FW_VERSION);
}

static void read_power(mf_app_t *a, uint64_t now)
{
	int pct, mv;
	bool chg = a->hal.power.charging(a->hal.power.ctx);

	/* busy: a segment is open, a relay is connected or the cable is in; the battery model is told, since one current reading of the awake processor is not the idle average */
	mf_port_power_set_active(a->rec.amb_open || a->rec.cap_active || a->hal.ble.connected(a->hal.ble.ctx) || chg);
	pct = a->hal.power.battery_pct(a->hal.power.ctx);
	if (pct >= 0) {
		a->dev.battery_pct = (uint8_t)pct;
	}
	/* a cell that stays below the limit for three readings in a row, off the charger, powers the device off (core/mf_battery_guard.h). A board that
	 * cannot sense the cell, or a reading that failed, reports -1 and counts for nothing. */
	mv = mf_port_battery_mv();
	if (mv >= 0 && mf_battery_guard_feed(&a->batt, (uint16_t)MIN(mv, UINT16_MAX), chg) && a->hal.power.power_off && !a->po_wanted) {
		LOG_WRN("battery critical: %d mV for %d readings in a row, powering off", mv, MF_BATT_CRITICAL_SAMPLES);
		a->po_wanted = true;
		a->po_at = now;
		mf_battery_guard_init(&a->batt);        /* a power off that did not happen (a stand in, a refused arm) is tried again after three new readings */
	}
	if (chg != a->charging || now == 0) {
		a->charging = chg;
		mf_dev_set_charging(&a->dev, chg, now);
		a->adv_until = 0;                   /* the charger cable restarts the fast advertising phase */
	}
}

/* ---------------------------------------------------------------- the version floor and the update record (core/mf_floor.h, docs/ota-ble.md) */

static void send(mf_app_t *a, const char *json, int len);

/* The state of the update and the floor, as the capability record says them. The relay that is connected hears the change at once; one that connects later gets it with the record. */
static void floor_say(mf_app_t *a, const mf_update_report_t *r, bool tell)
{
	mf_capability_t *c = &a->dev.cap;

	snprintf(c->update, sizeof(c->update), "%s", mf_upd_state_name(r->state));
	snprintf(c->update_version, sizeof(c->update_version), "%s", r->version);
	snprintf(c->fw_floor, sizeof(c->fw_floor), "%s", a->floor.floor[0] ? a->floor.floor : CONFIG_MF_UPDATE_MIN_VERSION);
	a->cap = *c;
	if (tell && a->hal.ble.connected(a->hal.ble.ctx)) {
		send(a, a->cap_json, mf_capability_json(c, a->cap_json, sizeof(a->cap_json)));
	}
}

/* The floor in the port (the upload check) and in the capability record. */
static void floor_publish(mf_app_t *a)
{
	mf_capability_t *c = &a->dev.cap;

	snprintf(c->fw_floor, sizeof(c->fw_floor), "%s", a->floor.floor[0] ? a->floor.floor : CONFIG_MF_UPDATE_MIN_VERSION);
	a->cap = *c;
	if (a->hal.update.set_floor) {
		a->hal.update.set_floor(a->hal.update.ctx, c->fw_floor);
	}
}

static void floor_write(mf_app_t *a)
{
	const mf_kv_t *kv = &a->hal.boot.kv;
	uint8_t blob[MF_FLOOR_REC_LEN];

	if (!kv->write) {
		return;
	}
	if (mf_floor_rec_encode(&a->floor, blob) > 0 && kv->write(kv->ctx, blob, sizeof(blob)) != 0) {
		LOG_WRN("the record of the update could not be saved");
	}
}

/* At start: read the record, say "kept" when there is one, and publish the floor. */
static void floor_start(mf_app_t *a, uint64_t now)
{
	const mf_kv_t *kv = &a->hal.boot.kv;
	mf_update_report_t rep;
	uint8_t blob[MF_FLOOR_REC_LEN + 4];

	memset(&a->floor, 0, sizeof(a->floor));
	a->floor_have = false;
	a->floor_done = false;
	a->floor_at = now + MF_FLOOR_RAISE_MS;
	if (kv->read) {
		int n = kv->read(kv->ctx, blob, sizeof(blob));

		a->floor_have = n > 0 && mf_floor_rec_decode(blob, (size_t)n, &a->floor);
		if (!a->floor_have) {
			memset(&a->floor, 0, sizeof(a->floor));
		}
	}
	mf_floor_report(a->floor_have ? &a->floor : NULL, a->cap.fw_version, &rep);
	floor_say(a, &rep, false);
	floor_publish(a);
}

/* After MF_FLOOR_RAISE_MS of running, this image's version becomes the floor and the record is written (only when it changed, to spare the flash). */
static void floor_step(mf_app_t *a, uint64_t now)
{
	mf_floor_rec_t old = a->floor;

	if (a->floor_done || now < a->floor_at) {
		return;
	}
	a->floor_done = true;
	snprintf(a->floor.version, sizeof(a->floor.version), "%s", a->cap.fw_version);
	mf_floor_raise(&a->floor, a->cap.fw_version);
	if (!a->floor_have || memcmp(&old, &a->floor, sizeof(old)) != 0) {
		mf_update_report_t rep = {.state = MF_UPD_KEPT};

		a->floor_have = true;
		snprintf(rep.version, sizeof(rep.version), "%s", a->cap.fw_version);
		floor_write(a);
		floor_say(a, &rep, true);
		floor_publish(a);
	}
}

/* A signed update_mode may name a floor to keep. It only raises. */
static void floor_command(mf_app_t *a, const char *min_version)
{
	if (min_version[0] && mf_floor_raise(&a->floor, min_version)) {
		if (a->floor.version[0] == '\0') {
			snprintf(a->floor.version, sizeof(a->floor.version), "%s", a->cap.fw_version);
		}
		a->floor_have = true;
		floor_write(a);
		floor_publish(a);
	}
}

/* ---------------------------------------------------------------- the watchdog (core/mf_watchdog.h, docs/watchdog.md) */

static void wd_feed(mf_app_t *a)
{
	if (a->wd_on) {
		a->hal.wdt.feed(a->hal.wdt.ctx);
	}
}

/* As early as the port allows: the reset cause and the retained record are read, the record is put back for the next reset, and the hardware watchdog starts. A start up
 * that hangs (before the loop runs) is therefore reset too, and a trial image that cannot even start reverts. The start up feeds it by hand (wd_feed). */
static void wd_start(mf_app_t *a, uint64_t now)
{
	const mf_wdt_t *w = &a->hal.wdt;
	uint8_t next[MF_WD_RET_LEN];
	uint8_t *ret = w->retained ? w->retained(w->ctx) : NULL;
	mf_reset_t cause = w->cause ? w->cause(w->ctx) : MF_RESET_NONE;
	int rc;

	mf_wd_init(&a->wd, now);
	mf_wd_boot_reason(cause, ret, &a->boot_why, next);
	if (ret) {
		memcpy(ret, next, sizeof(next));
	}
	if (a->boot_why.reason == MF_RESET_WATCHDOG) {
		LOG_ERR("the last run was reset by the watchdog (%u in a row), stuck: %s%s", a->boot_why.count,
			(a->boot_why.stuck & (1u << MF_WD_APP)) ? "app " : "", (a->boot_why.stuck & (1u << MF_WD_AUDIO)) ? "audio " : (a->boot_why.stuck ? "" : "not named"));
	} else if (a->boot_why.reason != MF_RESET_NONE) {
		LOG_INF("start after a reset: %s", mf_reset_name(a->boot_why.reason));
	}
	if (!w->supported || !w->start) {
		LOG_INF("no hardware watchdog in this image");
		return;
	}
	rc = w->start(w->ctx, WD_TIMEOUT_MS);
	if (rc != 0) {
		LOG_WRN("the hardware watchdog did not start: %d (this image runs without)", rc);
		return;
	}
	a->wd_on = true;
	LOG_INF("hardware watchdog on: %u ms, fed while the loops check in", WD_TIMEOUT_MS);
}

/* The capability record says why the chip started (and which loops were stuck after a watchdog reset). */
static void wd_report(mf_app_t *a)
{
	mf_capability_t *c = &a->dev.cap;

	snprintf(c->boot_cause, sizeof(c->boot_cause), "%s", mf_reset_name(a->boot_why.reason));
	c->boot_stuck = a->boot_why.stuck;
	c->boot_count = a->boot_why.count;
	a->cap = *c;
}

/* ---------------------------------------------------------------- safe mode and the crash note (core/mf_safe.h, docs/safe-mode.md) */

/* The id of the running image: the version, the profile hash and, where the board has an MCUboot image, its hash. A new image has a new id, and a new id starts a new count of
 * crashes. It is never 0. */
static uint32_t image_id(const mf_app_t *a)
{
	uint32_t id = mf_crc32(0, CONFIG_MF_FW_VERSION, strlen(CONFIG_MF_FW_VERSION));

	id = mf_crc32(id, CONFIG_MF_PROFILE_HASH, strlen(CONFIG_MF_PROFILE_HASH));
	if (a->hal.update.running_sha256 != NULL) {
		id = mf_crc32(id, a->hal.update.running_sha256, 32);
	}
	return id != 0 ? id : 1u;
}

enum { CROP_STAGE, CROP_ANNOUNCE_WD, CROP_UNANNOUNCE, CROP_GOOD, CROP_RETRY, CROP_CLEAR, CROP_LONG };

static uint8_t *crash_ram(const mf_app_t *a)
{
	return a->hal.wdt.retained_crash ? a->hal.wdt.retained_crash(a->hal.wdt.ctx) : NULL;
}

/* One change to the note in RAM: read it, change it, write it back, with interrupts locked, because the supervisor thread and the fatal error handler write the same bytes.
 * A port without the retained RAM does nothing, and the recorder never counts a crash. */
static void crash_op(mf_app_t *a, int op, uint8_t arg, uint64_t now)
{
	uint8_t *ram = crash_ram(a);
	unsigned int key;
	mf_crash_t r;

	if (ram == NULL) {
		return;
	}
	key = irq_lock();
	(void)mf_safe_ret_load(ram, a->image, &r);
	switch (op) {
	case CROP_STAGE:
		mf_safe_set_stage(&r, (mf_stage_t)arg);             /* the step `run` ends the start: the mark that says it is under way goes */
		break;
	case CROP_ANNOUNCE_WD:                                  /* arg: the loops that are stuck */
		a->wd_before = r;                                   /* kept, in case the stall ends before the chip runs out (only the supervisor thread comes here and to CROP_UNANNOUNCE) */
		mf_safe_announce(&r, MF_CRASH_WATCHDOG, (arg & (1u << MF_WD_APP)) ? MF_TASK_APP : (arg & (1u << MF_WD_AUDIO)) ? MF_TASK_AUDIO : MF_TASK_SUPERVISOR, arg, 0, now);
		break;
	case CROP_UNANNOUNCE:
		mf_safe_unannounce(&r, &a->wd_before);
		break;
	case CROP_GOOD:                                         /* arg: the mode of this run */
		mf_safe_mark_good(&r, (mf_boot_mode_t)arg);
		break;
	case CROP_LONG:                                         /* arg: the mode of this run */
		mf_safe_mark_long(&r, (mf_boot_mode_t)arg);
		break;
	case CROP_RETRY:
		mf_safe_retry(&r);
		break;
	default:
		mf_safe_clear(&r);
		break;
	}
	mf_crash_encode(&r, ram);
	irq_unlock(key);
}

static void stage(mf_app_t *a, mf_stage_t s)
{
	crash_op(a, CROP_STAGE, (uint8_t)s, 0);
}

/* At the start, once the reason for the reset is known: decide full, degraded or safe, and write the new record (the note of the last crash stays in it). */
static void safe_start(mf_app_t *a)
{
	uint8_t *ram = crash_ram(a);

	mf_safe_boot_cell(a->boot_why.reason, ram, a->image, mf_port_battery_mv(), &a->safe);      /* the cell tells a flat battery from a hang in the last start (docs/safe-mode.md) */
	if (ram != NULL) {
		mf_crash_encode(&a->safe.rec, ram);
	}
	if (a->safe.crashed) {
		LOG_ERR("the last run ended in a crash (%s, at the %s step, %u in a row)", mf_crash_reason_name(a->safe.rec.reason), mf_stage_name(a->safe.rec.cstage), a->safe.rec.run);
	}
	if (a->safe.mode == MF_BOOT_SAFE) {
		LOG_ERR("SAFE MODE: Bluetooth, the keys and the update door only. No microphone, no encoder, the card is not touched");
	} else if (a->safe.mode == MF_BOOT_DEGRADED) {
		LOG_ERR("DEGRADED START: leaving out the part that failed last (skip mask 0x%02x)", a->safe.skip);
	}
}

/* The capability record says what is wrong, when something is: the mode, the parts that did not start, and the note of the last crash. Nothing is added to a healthy recorder. */
static void health_report(mf_app_t *a)
{
	mf_capability_t *c = &a->dev.cap;
	const mf_crash_t *r = &a->safe.rec;

	memset(&c->health, 0, sizeof(c->health));
	c->health.mode = (uint8_t)a->safe.mode;
	c->health.faults = a->faults;
	if (r->reason != MF_CRASH_NONE) {
		c->health.crash_reason = r->reason;
		c->health.crash_stage = r->cstage;
		c->health.crash_task = r->task;
		c->health.crash_run = r->run;
		c->health.crash_total = r->total;
		c->health.crash_up_s = r->up_s;
		c->health.crash_pc = r->pc;
	}
	a->cap = *c;
}

static void pulse(mf_app_t *a, mf_pulse_t kind);

#define HOLD_PULSE_MS 700                                       /* the long pulse is 600 ms (ports/zephyr/mf_indicators.c): the restart waits for it to end */

/* The owner held the button for 10 seconds while the recorder started: the count of crashes and the retries are cleared. A safe or degraded start then restarts the chip, after the
 * long pulse has finished, to try the whole recorder. A full start has nothing to restart for, so a button that is still held after the restart does not loop. */
static void safe_hold(mf_app_t *a)
{
	LOG_WRN("button held for %u s at power on: crash count and retries cleared", MF_SAFE_HOLD_MS / 1000u);
	crash_op(a, CROP_CLEAR, 0, 0);
	pulse(a, MF_PULSE_LONG);
	if (a->safe.mode != MF_BOOT_FULL && a->hal.wdt.restart != NULL && !a->restarting) {
		a->restarting = true;
		for (int ms = 0; ms < HOLD_PULSE_MS; ms += 50) {      /* the watchdog is fed by hand, as in the rest of the start */
			k_msleep(50);
			wd_feed(a);
		}
		a->hal.wdt.restart(a->hal.wdt.ctx);                     /* nothing is open yet: the recorder has not started */
	}
}

/* Once per pass: a good start clears the count, a safe or degraded start gives its light signal, and after a quiet half hour it tries a full start again, a few times at most. */
static void safe_step(mf_app_t *a, uint64_t clock)
{
	uint64_t now = clock - a->boot_ms;                      /* the time since this start: the clock may have run before it, and a wall clock does not exist yet */

	if (!a->good_done && mf_safe_good(now, a->ble_ok)) {
		a->good_done = true;
		crash_op(a, CROP_GOOD, (uint8_t)a->safe.mode, now);
		LOG_INF("a good start: %u s with the radio up", (unsigned int)(now / 1000u));
	}
	if (!a->long_done && mf_safe_long(now, a->ble_ok)) {
		a->long_done = true;
		crash_op(a, CROP_LONG, (uint8_t)a->safe.mode, now);          /* a whole start that ran for half an hour: the crashes in a row are not counted from before it */
	}
	if (a->safe.mode == MF_BOOT_FULL || a->restarting) {
		return;
	}
	if (clock >= a->blink_at) {
		a->blink_at = clock + MF_SAFE_BLINK_MS;
		pulse(a, MF_PULSE_SHORT);
	}
	{
		/* idle: no phone, no update window, no power off asked, no recording, no pairing window, and the time that the keys may follow the pairing hold is over */
		bool idle = !a->hal.ble.connected(a->hal.ble.ctx) && !a->upd.ble_open && !a->po_wanted && !a->rec.amb_open && !a->rec.cap_active &&
			    !mf_pair_window_open(&a->pair) && clock >= a->enroll_until;
		uint64_t quiet = mf_safe_quiet_ms(&a->busy_at, idle, now);
		uint8_t *ram = crash_ram(a);
		mf_crash_t r;

		if (a->hal.wdt.restart != NULL && ram != NULL) {
			(void)mf_safe_ret_load(ram, a->image, &r);
			if (mf_safe_retry_due(&r, a->safe.mode, quiet, idle)) {
				LOG_WRN("%s start, quiet for %u min: restarting to try the whole recorder (try %u of %u)", mf_boot_mode_name(a->safe.mode), (unsigned int)(quiet / 60000u),
					r.retries + 1u, MF_SAFE_RETRIES);
				a->restarting = true;
				mf_app_shutdown(a);
				crash_op(a, CROP_RETRY, 0, now);
				a->hal.wdt.restart(a->hal.wdt.ctx);
			}
		}
	}
}

/* The first time the feed is withheld in a stall: the retained record names the stuck loops for the next start, and an image on trial writes "failed, hang" into the record of
 * the update, so that the old image, which MCUboot brings back at the reset that follows, says why. A hung loop may hold a lock: nothing here stops, saves or waits for it. */
static void wd_trip(mf_app_t *a, uint8_t stale)
{
	const mf_wdt_t *w = &a->hal.wdt;
	uint8_t *ret = w->retained ? w->retained(w->ctx) : NULL;

	LOG_ERR("watchdog: %s%s stuck, the feed is withheld, the chip resets in about %u s", (stale & (1u << MF_WD_APP)) ? "app " : "", (stale & (1u << MF_WD_AUDIO)) ? "audio " : "",
		WD_TIMEOUT_MS / 1000u);
	if (ret) {
		mf_wd_ret_t r = {.stale = stale, .resets = a->boot_why.count};

		mf_wd_ret_encode(&r, ret);
	}
	crash_op(a, CROP_ANNOUNCE_WD, stale, a->hal.clock.mono_ms(a->hal.clock.ctx) - a->boot_ms);        /* the next reset is a crash, and the note says where */
}

/* The stall ended before the chip ran out: the next reset is not a crash after all. The retained record stops naming the stuck loops too, or a later reset that the chip gives no
 * cause for (a bootloader cleared it) would be read as the watchdog's. */
static void wd_untrip(mf_app_t *a)
{
	const mf_wdt_t *w = &a->hal.wdt;
	uint8_t *ret = w->retained ? w->retained(w->ctx) : NULL;

	if (ret) {
		mf_wd_ret_t r = {.stale = 0, .resets = a->boot_why.count};

		mf_wd_ret_encode(&r, ret);
	}
	crash_op(a, CROP_UNANNOUNCE, 0, 0);
}

/* One look of the supervisor, from a thread of its own (main.c) every MF_WD_PERIOD_MS, and called by the tests. It feeds the hardware watchdog only when every loop
 * that must run has checked in lately. The application loop checks in itself (mf_app_poll); the microphone reader is asked through the port. */
void mf_app_supervise(mf_app_t *a)
{
	uint64_t now = a->hal.clock.mono_ms(a->hal.clock.ctx);
	uint32_t seen = 0;
	bool audio = mf_port_wd_audio(&seen);
	mf_wd_verdict_t v;
	bool was_tripped = a->wd.tripped;

	if (!a->wd_on) {
		return;
	}
	if (audio && !(a->wd.expected & (1u << MF_WD_AUDIO))) {
		mf_wd_expect(&a->wd, MF_WD_AUDIO, true, now);
	} else if (!audio && (a->wd.expected & (1u << MF_WD_AUDIO))) {
		mf_wd_expect(&a->wd, MF_WD_AUDIO, false, now);
	}
	if (audio) {
		mf_wd_checkin(&a->wd, MF_WD_AUDIO, seen);
	}
	v = mf_wd_step(&a->wd, now);
	if (v.feed) {
		wd_feed(a);
		if (was_tripped) {
			wd_untrip(a);
		}
	} else if (v.first) {
		wd_trip(a, v.stale);
	}
}

#define BOOT_HOLD_MS 2000

/* Holding the button while the board starts, for two seconds, switches the logging mode on or off (a long pulse, then a double one for
 * on). It is the way a tester starts it without a phone. A hold goes on through that switch to 10 seconds (safe_hold), and a hold that gets there puts the logging mode back. */
static void boot_gesture(mf_app_t *a)
{
	const mf_indicators_t *ind = &a->hal.ind;
	int held = 0;
	bool was;

	while (ind->button_down(ind->ctx) && held < BOOT_HOLD_MS) {
		k_msleep(50);
		held += 50;
	}
	if (held < BOOT_HOLD_MS) {
		return;
	}
	was = a->diag.log.enabled;
	mf_app_diag_set(&a->diag, &a->hal.storage, !was, false);
	ind->pulse(ind->ctx, MF_PULSE_LONG);
	if (a->diag.log.enabled) {
		k_msleep(700);
		ind->pulse(ind->ctx, MF_PULSE_DOUBLE);
		held += 700;
	}
	/* kept down to 10 seconds, the hold clears the count of crashes (safe_hold). The watchdog is fed by hand, as in the rest of the start. */
	while (held < MF_SAFE_HOLD_MS && ind->button_down(ind->ctx)) {
		k_msleep(50);
		held += 50;
		wd_feed(a);
	}
	if (held >= MF_SAFE_HOLD_MS && ind->button_down(ind->ctx)) {
		mf_app_diag_set(&a->diag, &a->hal.storage, was, false);         /* this was the 10 second hold, not the 2 second switch */
		safe_hold(a);
	}
	for (int i = 0; i < 100 && ind->button_down(ind->ctx); i++) {      /* until the button is let go, so the hold is not a memo */
		k_msleep(50);
		wd_feed(a);
	}
}

int mf_app_init(mf_app_t *a, const mf_capability_t *cap)
{
	static const mf_port_ble_events_t ev = {.connected = on_connected, .disconnected = on_disconnected, .received = on_received,
						.pair_request = on_pair_request, .pair_done = on_pair_done};
	mf_port_ble_events_t mine = ev;
	mf_rec_cfg_t rc = {0};
	uint64_t now;
	int err;

	memset(a, 0, sizeof(*a));
	a->adv_ms = -1;
	mine.ctx = a;
	mf_port_ble_set_events(&mine);

	/* docs/safe-mode.md: the interfaces that cannot fail, then the watchdog and the decision about this start, and only then the parts that can fail or hang. Bluetooth
	 * comes first of those. A card, a microphone or an encoder that does not start is replaced by a stand in that says "no card" or "no sound", the fault is kept for the
	 * capability record, and the recorder stays reachable. After repeated crashes the part that failed last is left out (degraded), and in safe mode so are the microphone, the encoder and the card. */
	mf_port_hal_init_early(&a->hal);
	now = a->hal.clock.mono_ms(a->hal.clock.ctx);
	a->boot_ms = now;
	a->image = image_id(a);
	mf_port_crash_set_image(a->image);
	mf_port_task_set(MF_TASK_APP, k_current_get());       /* the start runs on the thread that calls this; main.c names the loop's thread once it exists */
	wd_start(a, now);                      /* before anything that can hang: the radio, the card, the microphone, the keys, the boot hold */
	safe_start(a);
	stage(a, MF_STAGE_BLE);
	err = mf_port_ble_init(&a->hal.ble);
	if (err != 0) {
		LOG_ERR("Bluetooth did not start: %d", err);        /* nothing can be reached without it: the chip restarts after the watchdog's time, and the crash count follows */
		return err;
	}
	stage(a, MF_STAGE_STORAGE);
	if (a->safe.skip & MF_SKIP_STORAGE_INIT) {
		mf_port_storage_stub(&a->hal.storage);
	} else {
		err = mf_port_storage_init(&a->hal.storage);
		if (err != 0) {
			LOG_ERR("the card's port did not start: %d, going on with no card", err);
			mf_port_storage_stub(&a->hal.storage);
			a->faults |= MF_FAULT_STORAGE;
		}
	}
	wd_feed(a);
	stage(a, MF_STAGE_AUDIO);
	if (a->safe.skip & MF_SKIP_AUDIO) {
		mf_port_audio_stub(&a->hal.audio);
	} else {
		err = mf_port_audio_init(&a->hal.audio);
		if (err != 0) {
			LOG_ERR("the microphone did not start: %d, going on with no sound", err);
			mf_port_audio_stub(&a->hal.audio);
			a->faults |= MF_FAULT_MIC;
		}
	}
	stage(a, MF_STAGE_KEYS);                       /* the settings and the key storage open here: a hang is the keys', and does not make a degraded start leave out the microphone */
	mf_port_hal_init_kv(&a->hal);
	wd_feed(a);
	if (!(a->safe.skip & MF_SKIP_AUDIO) && !(a->faults & MF_FAULT_MIC)) {
		stage(a, MF_STAGE_ENCODER);
		err = mf_port_encoder_init();
		if (err != 0) {
			LOG_ERR("the encoder did not start: %d, going on with no sound", err);
			mf_port_audio_stub(&a->hal.audio);
			a->faults |= MF_FAULT_ENCODER;
		}
	}
	stage(a, MF_STAGE_KEYS);

	a->cap = *cap;
	device_id(&a->cap);
	snprintf(a->cap.profile, sizeof(a->cap.profile), "%s", CONFIG_MF_PROFILE);
	snprintf(a->cap.profile_hash, sizeof(a->cap.profile_hash), "%s", CONFIG_MF_PROFILE_HASH);
	a->cap.runtime_rev = CONFIG_MF_RUNTIME_REV;
	if (a->hal.update.running_sha256 != NULL) {               /* hashed once at boot by the port: the capability record says which image runs */
		for (int i = 0; i < 32; i++) {
			snprintf(a->cap.image_sha256 + 2 * i, 3, "%02x", a->hal.update.running_sha256[i]);
		}
	}
	a->view = (mf_storage_t){.ctx = &a->hal.storage, .sector_count = view_count, .read = view_read, .write = view_write, .sync = view_sync,
				 .present = a->hal.storage.present ? view_present : NULL,
				 .power = a->hal.storage.power && CONFIG_MF_CARD_IDLE_S > 0 ? view_power : NULL};
	mf_store_init(&a->store, &a->view, a->cap.device_id, NULL);
	mf_sec_init(&a->sec, &a->hal.crypto, a->hal.seckv.read ? &a->hal.seckv : NULL, a->cap.device_id);
	if (a->hal.crypto.gcm_seal) {
		err = mf_sec_start(&a->sec);       /* the device key, made at the first start, and the keys and counters saved last time */
		LOG_INF("keys: device key %s, %s", err == 0 ? "ready" : "NOT READY", mf_sec_enrolled(&a->sec) ? "enrolled: audio is sealed, commands are signed" : "not enrolled");
	}
	mf_store_set_sec(&a->store, &a->sec);
#ifdef CONFIG_MF_ENROLL_SERIAL
	mf_port_enroll_set_handler(on_enroll_line, a);
#endif
	mf_store_tick(&a->store, now);
	stage(a, MF_STAGE_MOUNT);
	if (a->safe.skip & MF_SKIP_MOUNT) {
		a->mount = MF_MOUNT_NO_CARD;       /* the card is not read, mounted, formatted or cleaned: its recordings stay as they are */
	} else {
		a->mount = mf_store_mount(&a->store);
	}
	wd_feed(a);
	LOG_INF("%s %s: card %s", a->cap.model, a->cap.device_id,
		a->mount == MF_MOUNT_OK ? "mounted" : a->mount == MF_MOUNT_BLANK ? "blank, waiting for the owner" :
		a->mount == MF_MOUNT_FOREIGN ? "foreign, waiting for the owner" : a->mount == MF_MOUNT_V1 ? "old ring" :
		a->mount == MF_MOUNT_NO_CARD ? "missing" : "unreadable");

	if (a->cap.storage.kind != MF_STORAGE_FLASH && a->hal.storage.sector_count && !(a->safe.skip & MF_SKIP_MOUNT)) {     /* a card reports its own size, whatever the capability's nominal one is */
		uint64_t sectors = a->hal.storage.sector_count(a->hal.storage.ctx);

		if (sectors > 0) {
			a->cap.storage.bytes = sectors * MF_SECTOR;
		}
	}
	mf_dev_init(&a->dev, &a->store, &a->cap, now);
	mf_dev_set_kv(&a->dev, &a->hal.kv);
	stage(a, MF_STAGE_RULES);
	if (a->safe.mode == MF_BOOT_SAFE) {
		LOG_INF("recording rules: defaults (safe mode does not read them)");
	} else {
		err = mf_dev_restore(&a->dev);                 /* the rules the relay last sent, before the recorder reads them */
		LOG_INF("recording rules: %s", err == 0 ? "restored" : err == -ENOENT ? "defaults (none saved)" : "defaults (the saved ones are damaged)");
	}
	read_power(a, 0);
	wd_report(a);
	health_report(a);
	floor_start(a, now);

	if (a->safe.skip & MF_SKIP_MOUNT) {                /* the log window is on the card: not touched */
		a->diag.cap = &a->cap;
		mf_diag_log_init(&a->diag.log);
	} else {
		mf_app_diag_init(&a->diag, &a->hal.storage, &a->cap, NULL);
	}
	mf_app_diag_register(&a->diag);
	wd_feed(a);
	boot_gesture(a);
	wd_feed(a);
	mf_wd_checkin(&a->wd, MF_WD_APP, a->hal.clock.mono_ms(a->hal.clock.ctx));     /* the loop starts now */
	mf_pair_init(&a->pair, a->hal.ind.button_down(a->hal.ind.ctx));                     /* after the boot hold: a button held through the start is never a pairing hold */
	if (a->hal.ble.pair_window) {
		a->hal.ble.pair_window(a->hal.ble.ctx, false);
	}

	rc.dev = &a->dev;
	rc.ind = &a->hal.ind;
	rc.encode = mf_port_encode;
	rc.preroll_buf = a->preroll;
	rc.preroll_cap = sizeof(a->preroll);
	mf_rec_init(&a->rec, &rc);
	mf_motion_init(&a->motion, NULL);
#ifdef CONFIG_MF_MIC_SLEEP
	if (a->hal.audio.sleep_enter && a->hal.audio.sleep_exit && a->hal.audio.sleep_wake) {
		mf_ms_cfg_t sc;

		mf_ms_cfg_default(&sc);
		sc.hold_ms = CONFIG_MF_MIC_SLEEP_HOLD_S * 1000u;
		sc.safety_ms = CONFIG_MF_MIC_SLEEP_SAFETY_S * 1000u;
		sc.margin_db10 = CONFIG_MF_MIC_SLEEP_MARGIN_DB * 10;
		sc.max_spl_db10 = CONFIG_MF_MIC_SLEEP_MAX_SPL_DB * 10;
#if DT_NODE_HAS_PROP(DT_PATH(zephyr_user), mic_gain)
		sc.spl_offset_db10 -= (int16_t)(((int)DT_PROP(DT_PATH(zephyr_user), mic_gain) - 0x28) * 5);   /* a gain of +10 dB puts the detector's levels 10 dB higher */
#endif
		mf_ms_init(&a->ms, &sc, now);
		a->ms_on = true;
		LOG_INF("microphone sleep: on (hold %d s, wake threshold %d dB above the background, never above %d dB SPL)", CONFIG_MF_MIC_SLEEP_HOLD_S,
			CONFIG_MF_MIC_SLEEP_MARGIN_DB, CONFIG_MF_MIC_SLEEP_MAX_SPL_DB);
	}
#endif

	stage(a, MF_STAGE_MIC_ON);
	if (a->hal.audio.power && a->hal.audio.power(a->hal.audio.ctx, true) != 0) {
		LOG_ERR("the microphone did not switch on, going on with no sound");
		mf_port_audio_stub(&a->hal.audio);
		a->ms_on = false;                              /* the stub has no sleep hooks */
		a->faults |= MF_FAULT_MIC;
		health_report(a);                              /* the capability record says so, and a capture is refused (mic_absent) */
	}
	stage(a, MF_STAGE_RUN);
	return 0;
}

void mf_app_shutdown(mf_app_t *a)
{
	uint64_t now = a->hal.clock.mono_ms(a->hal.clock.ctx);

	if (a->hal.audio.power) {
		(void)a->hal.audio.power(a->hal.audio.ctx, false);
	}
	mf_rec_stop(&a->rec, now);
	(void)mf_store_sync(&a->store);
	mf_app_diag_save(&a->diag, &a->hal.storage);          /* the log is saved with the ring: a reboot after a clean shutdown loses none of it */
}

/* ---------------------------------------------------------------- the relay session */

static void send(mf_app_t *a, const char *json, int len)
{
	if (len > 0) {
		(void)a->hal.ble.notify(a->hal.ble.ctx, (const uint8_t *)json, (size_t)len);
	}
}

static void send_status(mf_app_t *a, uint64_t now)
{
	send(a, a->json, mf_dev_status(&a->dev, now, a->json, sizeof(a->json)));
}

static void on_connect(mf_app_t *a, uint64_t now)
{
	int n;

	if (mf_dev_connect(&a->dev, a->peer, now, a->cap_json, sizeof(a->cap_json), a->json, sizeof(a->json)) != 0) {
		return;
	}
	send(a, a->cap_json, (int)strlen(a->cap_json));
	send(a, a->json, (int)strlen(a->json));
	n = mf_dev_pull(&a->dev, MF_PULL_CONNECT, now, a->offer, MF_DEV_PULL);
	for (int i = 0; i < n; i++) {
		send(a, a->json, mf_segment_json(a->cap.device_id, &a->offer[i], a->json, sizeof(a->json)));
	}
}

#define UPD_GUARD_MS 1000u             /* while the Bluetooth update window is open, the copy guard reads the cell this often */
#define UNPAIR_GRACE_MS 500u          /* after the answer to unpair or forget_phone: time for it to leave before the link is dropped */
#define ENROLL_AFTER_HOLD_MS 180000u   /* the 5 s hold opens the window for 60 s; keys may follow the pairing for three minutes from the hold */

/* The three commands that change who can open the audio and who can connect (they are signed: mf_auth_allow has been through). The phone's key is
 * stored or forgotten here; the bonds go a moment later, so the answer is not lost with the link. */
static int key_command(mf_app_t *a, uint64_t now)
{
	int rc;

	if (a->cmd.kind == MF_CMD_SET_VIEWER) {
		return mf_sec_set_viewer(&a->sec, a->cmd.viewer_pub);
	}
	rc = mf_sec_set_viewer(&a->sec, NULL);        /* forget_phone and unpair: the phone's key is gone, so no new segment is sealed to it */
	if (rc == 0) {
		a->unpair_wanted = true;              /* every bond goes: the Bluetooth stack has no way to drop one */
		a->unpair_at = now + UNPAIR_GRACE_MS;
	}
	return rc;
}

/* A signed update_mode (core/mf_update.h). The recorder checks that it is safe to open the door, answers, and only then acts: the answer
 * must leave before the door opens. The command carries the hash of the approved image: the port holds it and refuses `image test` and `image confirm` unless the
 * second slot holds exactly that image (docs/ota-ble.md). */
static void update_command(mf_app_t *a, uint64_t now)
{
	const mf_update_io_t *io = &a->hal.update;
	mf_update_target_t target = (mf_update_target_t)a->cmd.update_target;
	int pct = a->hal.power.battery_pct ? a->hal.power.battery_pct(a->hal.power.ctx) : -1;
	mf_update_state_t st = {
		.recording = a->rec.amb_open || a->rec.cap_active || a->po_wanted,
		.battery_pct = pct,
		.charging = a->charging,
		.usb_present = io->usb_present && io->usb_present(io->ctx),
		.usb_supported = io->usb_supported && io->usb_window,
		.ble_supported = io->ble_supported && io->ble_window,
		.copy_guard = io->copy_guard,
		.have_hash = a->cmd.update.has_sha,
	};
	mf_update_refusal_t why = mf_update_check(target, &st);

	if (why != MF_UPDATE_OK) {
		LOG_WRN("update_mode %s refused: %s", mf_update_target_name(target), mf_update_reason(why));
		send(a, a->json, mf_note_update_json((uint8_t)target, mf_update_reason(why), a->json, sizeof(a->json)));
		return;
	}
	floor_command(a, a->cmd.update.min_version);
	if (io->set_approved) {
		io->set_approved(io->ctx, a->cmd.update.sha);        /* the image that the server approved: the port checks the second slot against it before the copy */
	}
	send(a, a->json, mf_note_update_json((uint8_t)target, NULL, a->json, sizeof(a->json)));
	/* one window, one door: the one that the signed command named. The other door stays shut (the BLE service is not in the GATT table; the USB port refuses). */
	mf_update_open_ble(&a->upd, now);
	a->upd_door = (uint8_t)target;
	if (io->copy_allowed) {
		io->copy_allowed(io->ctx, pct >= MF_UPDATE_COPY_MIN_BATTERY_PCT);   /* the guard's verdict on the cell is in place before the first request */
		a->upd_guard_at = now + UPD_GUARD_MS;
	}
	if (target == MF_UPDATE_USB) {
		io->usb_window(io->ctx, true);
	} else {
		io->ble_window(io->ctx, true);
	}
}

/* The end of the update window, and the copy guard looking at the cell again. */
static void update_step(mf_app_t *a, uint64_t now)
{
	const mf_update_io_t *io = &a->hal.update;

	if (a->upd.ble_open && !mf_update_ble_open(&a->upd, now)) {
		if (a->upd_door == MF_UPDATE_USB && io->usb_window) {
			io->usb_window(io->ctx, false);
		} else if (io->ble_window) {
			io->ble_window(io->ctx, false);
		}
		if (io->set_approved) {
			io->set_approved(io->ctx, NULL);               /* the approval ends with the window */
		}
	}
	if (a->upd.ble_open && io->copy_allowed && now >= a->upd_guard_at) {
		int pct = a->hal.power.battery_pct ? a->hal.power.battery_pct(a->hal.power.ctx) : -1;

		a->upd_guard_at = now + UPD_GUARD_MS;
		io->copy_allowed(io->ctx, pct >= MF_UPDATE_COPY_MIN_BATTERY_PCT);        /* the cell can fall while the window is open: the port refuses the copy then */
	}
}

/* There is no sound to record: the microphone or the encoder did not start, or this start leaves them out. */
static bool mic_absent(const mf_app_t *a)
{
	return (a->faults & (MF_FAULT_MIC | MF_FAULT_ENCODER)) != 0 || (a->safe.skip & MF_SKIP_AUDIO) != 0;
}

static void session(mf_app_t *a, uint64_t now)
{
	struct inbox_msg m;
	int len;

	if (atomic_test_and_clear_bit(&a->flags, F_CONNECT)) {
		a->mfg_dirty = true;
		on_connect(a, now);
		mf_app_diag_link(&a->diag, now, true);
		a->adv_until = 0;                     /* a held device does not advertise: the schedule is looked at again */
	}
	if (atomic_test_and_clear_bit(&a->flags, F_DISCONNECT)) {
		a->mfg_dirty = true;
		mf_dev_disconnect(&a->dev, now);      /* a segment read in progress ends: the relay resumes it from its last good chunk */
		mf_app_diag_link(&a->diag, now, false);
		a->frame_len = 0;
		a->adv_until = 0;
	}
#ifdef CONFIG_MF_ENROLL_SERIAL
	while (k_msgq_get(&enroll_q, &m, K_NO_WAIT) == 0) {
		int n = mf_enroll_line(&a->sec, (const char *)m.data, m.len, now < a->enroll_until || mf_pair_window_open(&a->pair), a->json, sizeof(a->json));

		if (n > 0) {
			mf_port_enroll_reply(a->json, (size_t)n);
		}
	}
#endif
	while (k_msgq_get(&inbox, &m, K_NO_WAIT) == 0) {
		mf_auth_t au;
		int rc, er;

		a->adv_until = 0;                     /* a command can change the rules the schedule follows */
		a->mfg_dirty = true;                  /* and what is waiting (mark_sent, confirm) or who holds the device (set_order, handover) */
		len = mf_enroll_line(&a->sec, (const char *)m.data, m.len, now < a->enroll_until || mf_pair_window_open(&a->pair), a->json, sizeof(a->json));
		if (len >= 0) {                       /* the keys, from the owner's phone in the pairing window (docs/sec10-protocol.md section 7) */
			send(a, a->json, len);
			continue;
		}
		er = mf_auth_open(&a->sec, (const char *)m.data, m.len, now, &au);
		if (er != MF_AUTH_OK) {
			LOG_WRN("signed command refused: %s", mf_auth_reason((mf_auth_err_t)er));
			send(a, a->json, mf_note_unsigned_json("signed", mf_auth_reason((mf_auth_err_t)er), a->json, sizeof(a->json)));
			continue;
		}
		rc = mf_cmd_parse(au.inner, au.inner_len, &a->cmd);
		if (rc == 0 && (er = mf_auth_allow(&a->sec, &au, a->cmd.kind)) != MF_AUTH_OK) {
			/* unsigned, or signed by a key that may not do this: nothing runs, the microphone does not start, nothing is deleted */
			LOG_WRN("%s refused: %s", mf_cmd_name(a->cmd.kind), mf_auth_reason((mf_auth_err_t)er));
			send(a, a->json, mf_note_unsigned_json(mf_cmd_name(a->cmd.kind), mf_auth_reason((mf_auth_err_t)er), a->json, sizeof(a->json)));
			continue;
		}
		if (rc == 0 && a->cmd.kind == MF_CMD_READ_SEGMENT) {
			/* a frame is never split on the link: the chunk is what fits in one notification after the frame's own overhead */
			size_t room = a->hal.ble.data_max ? a->hal.ble.data_max(a->hal.ble.ctx) : 0;

			a->cmd.read.chunk = (uint16_t)MIN(a->cmd.read.chunk, room > MF_XFER_OVERHEAD ? room - MF_XFER_OVERHEAD : 0);
			a->frame_len = 0;
		}
		if (rc == 0 && a->cmd.kind == MF_CMD_FORMAT_CARD && (a->safe.skip & MF_SKIP_MOUNT)) {
			rc = -EPERM;                          /* a start that leaves the card alone never formats it, whoever signed the command (docs/safe-mode.md) */
		} else if (rc == 0) {
			rc = mf_dev_apply(&a->dev, &a->cmd, now);
		}
		if (rc == 0 && (a->cmd.kind == MF_CMD_SET_VIEWER || a->cmd.kind == MF_CMD_FORGET_PHONE || a->cmd.kind == MF_CMD_UNPAIR)) {
			rc = key_command(a, now);
		}
		if (rc == 0 && a->cmd.kind == MF_CMD_UPDATE_MODE) {
			update_command(a, now);               /* it sends its own answer: an ack, or the reason it will not */
		}
		if (rc == 0 && a->cmd.kind == MF_CMD_POWER_OFF) {
			if (!a->hal.power.power_off) {
				rc = -ENOTSUP;                /* a board without a power off is not acknowledged: the relay sees no ack */
			} else if (!a->po_wanted) {
				a->po_wanted = true;
				a->po_at = now + POWER_OFF_GRACE_MS;
			}
		}
		if (rc != 0) {
			LOG_WRN("command refused: %d", rc);
		}
		if (rc == 0 && a->cmd.kind == MF_CMD_CAPTURE) {
			/* the recorder obeys, and its note is the answer (started, stopped, or refused with the reason). A device that is
			 * about to power off starts nothing. */
			if (a->po_wanted && a->cmd.capture.on) {
				mf_capture_note_t n = {.state = MF_CAPTURE_REFUSED, .reason = MF_CAPTURE_R_POWER_OFF, .by_command = true, .rec = a->cmd.capture.rec};

				send(a, a->json, mf_note_capture_json(&n, a->json, sizeof(a->json)));
			} else if (mic_absent(a) && a->cmd.capture.on) {
				/* no sound to record (the microphone or the encoder did not start, or this is safe mode): "busy" is the nearest reason the protocol has. The capability record says why. */
				mf_capture_note_t n = {.state = MF_CAPTURE_REFUSED, .reason = MF_CAPTURE_R_BUSY, .by_command = true, .rec = a->cmd.capture.rec};

				send(a, a->json, mf_note_capture_json(&n, a->json, sizeof(a->json)));
			} else {
				send(a, a->json, mf_rec_capture(&a->rec, &a->cmd, now, a->json, sizeof(a->json)));
			}
		}
		if (rc == 0 && a->cmd.kind == MF_CMD_LISTEN) {
			/* the recorder opens the microphone for one turn, and its note is the answer (started, or refused with the reason) */
			if (a->po_wanted) {
				mf_listen_note_t n = {.state = MF_LISTEN_REFUSED, .reason = MF_LISTEN_R_POWER_OFF};

				memcpy(n.thread_id, a->cmd.listen.thread_id, sizeof(n.thread_id));
				send(a, a->json, mf_note_listen_json(&n, a->json, sizeof(a->json)));
			} else if (mic_absent(a)) {
				mf_listen_note_t n = {.state = MF_LISTEN_REFUSED, .reason = MF_LISTEN_R_BUSY};

				memcpy(n.thread_id, a->cmd.listen.thread_id, sizeof(n.thread_id));
				send(a, a->json, mf_note_listen_json(&n, a->json, sizeof(a->json)));
			} else {
				send(a, a->json, mf_rec_listen(&a->rec, &a->cmd, now, a->json, sizeof(a->json)));
			}
		}
		if (rc == 0 && a->cmd.kind == MF_CMD_CUE) {
			mf_rec_cue(&a->rec, (mf_cue_t)a->cmd.cue);
		}
		send(a, a->json, mf_dev_reply_json(&a->dev, &a->cmd, rc, a->json, sizeof(a->json)));
		send_status(a, now);                  /* the relay always sees the result */
	}
	if (a->hal.ble.connected(a->hal.ble.ctx)) {
		while ((len = mf_dev_take_note_json(&a->dev, a->json, sizeof(a->json))) > 0) {
			send(a, a->json, len);
		}
	}
}

/* A segment read: hand the link the frames of the range, as many as it takes this pass. A link with no room is not an error (-ENOMEM,
 * -EAGAIN): the frame waits here and goes first on the next pass. Any other refusal ends the read; the relay asks again. */
#define FRAMES_PER_PUMP 4

static void pump_frames(mf_app_t *a)
{
	for (int i = 0; i < FRAMES_PER_PUMP; i++) {
		int rc;

		if (a->frame_len == 0) {
			int n = mf_dev_next_frame(&a->dev, a->frame, sizeof(a->frame));

			if (n < 0) {
				LOG_WRN("segment read stopped: %d", n);
			}
			if (n <= 0) {
				return;
			}
			a->frame_len = n;
		}
		rc = a->hal.ble.notify_data(a->hal.ble.ctx, a->frame, (size_t)a->frame_len);
		if (rc == 0) {
			mf_app_diag_sent(&a->diag, a->hal.clock.mono_ms(a->hal.clock.ctx), (uint32_t)a->frame_len, 0);
			a->frame_len = 0;
		} else if (rc == -ENOMEM || rc == -EAGAIN) {
			mf_app_diag_sent(&a->diag, a->hal.clock.mono_ms(a->hal.clock.ctx), 0, 1);       /* offered again: a retry */
			return;
		} else {
			LOG_WRN("segment frame refused: %d", rc);
			a->frame_len = 0;
			mf_xfer_cancel(&a->dev.xfer);
			return;
		}
	}
}

/* ---------------------------------------------------------------- power off */

/* The relay has been acknowledged: stop the recorder and save the ring once, then wait for the button to be up before the wake is armed
 * (core/mf_poweroff.h). Each pass takes one look; on a board the call that arms the wake does not return. */
static void power_off_step(mf_app_t *a, uint64_t now)
{
	mf_po_action_t act;
	int rc;

	if (!a->po_started) {
		mf_app_shutdown(a);
		mf_poweroff_start(&a->po, now);
		a->po_started = true;
	}
	act = mf_poweroff_poll(&a->po, a->hal.ind.button_down(a->hal.ind.ctx), now);
	if (act == MF_PO_WAIT) {
		return;
	}
	rc = a->hal.power.power_off(a->hal.power.ctx, act == MF_PO_ARM_ON_RELEASE);
	if (rc == -EAGAIN) {
		mf_poweroff_again(&a->po);            /* the button changed under the interrupt lock: wait again */
		return;
	}
	if (rc != 0) {
		LOG_WRN("power off failed: %d", rc);
	}
	a->po_wanted = false;                         /* only a stand in gets here */
	a->po_started = false;
}

bool mf_app_powering_off(const mf_app_t *a)
{
	return a->po_wanted;
}

/* ---------------------------------------------------------------- pairing */

static void pulse(mf_app_t *a, mf_pulse_t kind)
{
	if (a->hal.ind.pulse) {
		a->hal.ind.pulse(a->hal.ind.ctx, kind);
	}
}

/* The owner's gestures and the port's pairing events, once per pass. A port without pairing (NULL tables) skips all of it. */
static void pair_step(mf_app_t *a, uint64_t now)
{
	const mf_ble_t *ble = &a->hal.ble;
	uint32_t ev = 0;
	bool recording = a->rec.cap_active || a->rec.meet_active || a->rec.amb_open;

	if (!ble->pair_window) {
		return;
	}
	if (atomic_test_and_clear_bit(&a->flags, F_PAIR_REQUEST) && !mf_pair_request(&a->pair, now)) {
		ble->pair_decide(ble->ctx, false);          /* no window: the port refused it before, this is a late request */
	}
	if (atomic_test_and_clear_bit(&a->flags, F_PAIR_OK)) {
		if (mf_pair_done(&a->pair)) {
			pulse(a, MF_PULSE_DOUBLE);
		}
		a->mfg_dirty = true;                        /* the advertisement tells more once a bond exists */
	}
	if (atomic_test_and_clear_bit(&a->flags, F_PAIR_FAIL) && mf_pair_done(&a->pair)) {
		pulse(a, MF_PULSE_LONG);
	}
	ev = mf_pair_frame(&a->pair, a->hal.ind.button_down(a->hal.ind.ctx), recording, a->rec.meet_active, now);
	if (ev & MF_PAIR_EV_DROP_CAPTURE) {
		a->events |= mf_rec_drop_capture(&a->rec, now);
	}
	if (ev & MF_PAIR_EV_OPENED) {
		pulse(a, MF_PULSE_DOUBLE);
		a->enroll_until = now + ENROLL_AFTER_HOLD_MS;   /* an enrolled recorder takes new keys from the owner's phone for a while after the hold */
		mf_dev_reset_event(&a->dev, now);           /* the phone has to find the recorder now: fast advertising */
		a->adv_until = 0;
	}
	if (ev & MF_PAIR_EV_ACCEPT) {
		ble->pair_decide(ble->ctx, true);
	}
	if (ev & MF_PAIR_EV_REJECT) {
		ble->pair_decide(ble->ctx, false);
	}
	if (ev & MF_PAIR_EV_REMIND) {
		pulse(a, MF_PULSE_SHORT);
	}
	if (ev & MF_PAIR_EV_UNPAIR) {
		if (ble->unpair_all) {
			(void)ble->unpair_all(ble->ctx);
		}
		pulse(a, MF_PULSE_LONG);
		a->mfg_dirty = true;                        /* with no bond the advertisement says nothing about the recorder */
	} else if (ev & MF_PAIR_EV_TIMEOUT) {
		pulse(a, MF_PULSE_LONG);
	}
	if (mf_pair_window_open(&a->pair) != a->pair_window_sent) {
		a->pair_window_sent = !a->pair_window_sent;
		ble->pair_window(ble->ctx, a->pair_window_sent);
	}
	if (ble->bonded && ble->bonded(ble->ctx) != a->bond_seen) {
		a->bond_seen = !a->bond_seen;
		a->mfg_dirty = true;
	}
}

/* ---------------------------------------------------------------- the microphone's sleep (core/mf_micsleep.h) */

/* One look per pass, after the relay's commands (a capture that was just asked for wakes the microphone in the same pass). */
static void mic_sleep_step(mf_app_t *a, uint64_t now)
{
	mf_audio_t *au = &a->hal.audio;
	mf_ms_in_t in = {.busy = mf_rec_busy(&a->rec), .button = a->hal.ind.button_down(a->hal.ind.ctx)};
	mf_ms_act_t act;

	if (mf_ms_asleep(&a->ms)) {
		in.wake_pin = au->sleep_wake(au->ctx) > 0;
	}
	act = mf_ms_step(&a->ms, &in, now);
	if (act == MF_MS_ACT_SLEEP) {
		int rc = au->sleep_enter(au->ctx, a->ms.level);
		int w = rc == 0 ? au->sleep_wake(au->ctx) : 0;

		if (rc == 0) {
			mf_rec_mic_slept(&a->rec);
		} else {
			LOG_WRN("microphone sleep: the hardware could not be armed (%d): it listens all the time from now on", rc);
		}
		mf_ms_entered(&a->ms, rc == 0, w > 0, now);
	} else if (act == MF_MS_ACT_WAKE) {
		int rc = au->sleep_exit(au->ctx);

		if (rc != 0) {
			LOG_WRN("microphone sleep: the wake could not restart the microphone (%d), try %u", rc, (unsigned)a->ms.wake_tries + 1u);
		}
		mf_ms_woke(&a->ms, rc == 0, now);
	}
}

/* ---------------------------------------------------------------- one pass */

void mf_app_poll(mf_app_t *a)
{
	int16_t pcm[MF_FRAME_SAMPLES];
	uint64_t now = a->hal.clock.mono_ms(a->hal.clock.ctx);
	mf_adv_t adv;
	uint32_t pass_events = 0;

	if (a->po_wanted && now >= a->po_at) {
		power_off_step(a, now);
	}
	pair_step(a, now);
	update_step(a, now);
	if (a->unpair_wanted && now >= a->unpair_at) {
		a->unpair_wanted = false;
		if (a->hal.ble.unpair_all) {
			(void)a->hal.ble.unpair_all(a->hal.ble.ctx);
		}
		pulse(a, MF_PULSE_LONG);
		a->mfg_dirty = true;                  /* with no bond the advertisement says nothing about the recorder */
	}
	mf_store_tick(&a->store, now);
	if (a->hal.ind.motion && a->hal.ind.motion(a->hal.ind.ctx) && mf_motion_wake(&a->motion, now)) {
		/* picked up or moved: back to fast advertising, and the speech detector learns the new surroundings quickly */
		mf_dev_reset_event(&a->dev, now);
		mf_vad_relearn(&a->rec.vad);
		a->adv_until = 0;                   /* the schedule changed */
	}

	for (int i = 0; i < FRAMES_PER_POLL && a->hal.audio.read_frame(a->hal.audio.ctx, pcm) > 0; i++) {
		a->mic_seen = true;
		if (a->store.mounted) {
			bool down = mf_pair_button(&a->pair, a->hal.ind.button_down(a->hal.ind.ctx));
			uint32_t ev;

			if (a->ms_on) {
				down = mf_ms_button(&a->ms, down);           /* a press that woke the microphone and ended before this frame still counts once */
			}
			ev = mf_rec_frame(&a->rec, pcm, down, now);
			a->events |= ev;
			pass_events |= ev;
			a->frames++;
			mf_app_diag_frame(&a->diag, &a->rec.vad);
			if (a->ms_on) {
				mf_ms_frame(&a->ms, a->rec.vad.last_voiced, a->rec.vad.active, a->rec.vad.floor_db, a->rec.vad.frames, now);
			}
		}
	}

	if (now - a->t_card >= CARD_POLL_MS) {
		a->t_card = now;
		if (a->safe.skip & MF_SKIP_MOUNT) {
			/* the card is left alone: polling it would mount it */
		} else {
			(void)mf_store_poll_card(&a->store);
		}
		if (mf_store_sleep_if_idle(&a->store, CONFIG_MF_CARD_IDLE_S * 1000u)) {
			LOG_INF("card idle: its supply is off until the next access");
		}
	}
	if (now - a->t_power >= POWER_POLL_MS) {
		a->t_power = now;
		read_power(a, now);
	}

	if (a->events) {
		a->adv_until = 0;                   /* a memo press and the like change the schedule */
	}
	adv = mf_dev_adv(&a->dev, now);
	if ((int64_t)adv.interval_ms != a->adv_ms) {
		if (a->hal.ble.advertise(a->hal.ble.ctx, adv.interval_ms) == 0) {
			a->adv_ms = adv.interval_ms;
			a->ble_ok = true;
		}
	}
	floor_step(a, now);
	safe_step(a, now);

	session(a, now);
	if (a->ms_on) {
		mic_sleep_step(a, now);
		if (a->diag.log.enabled) {
			mf_diag_log_sleep(&a->diag.log, mf_ms_asleep_ms(&a->ms, now), a->ms.stats.wakes_speech, a->ms.stats.wakes_empty, a->ms.stats.immediate,
					  mf_ms_why_name(mf_ms_off_because(&a->ms)));
		}
	}
	if (a->hal.ble.set_mfg && !mf_store_asleep(&a->store) && (a->mfg_dirty || pass_events || !a->mfg_set)) {
		uint8_t mfg[MF_ADV_MFG_LEN];

		a->mfg_dirty = false;
		a->t_mfg = now;
		mf_dev_adv_mfg(&a->dev, mfg);
		if (a->hal.ble.bonded && !a->hal.ble.bonded(a->hal.ble.ctx)) {
			mf_adv_mfg_hide(mfg);              /* no bond: the advertisement does not say that a memo waits */
		}
		if (!a->mfg_set || memcmp(mfg, a->mfg, sizeof(mfg)) != 0) {
			if (a->hal.ble.set_mfg(a->hal.ble.ctx, mfg, sizeof(mfg)) == 0) {
				memcpy(a->mfg, mfg, sizeof(mfg));
				a->mfg_set = true;
			}
		}
	}
	pump_frames(a);
	mf_app_diag_tick(&a->diag, now, pass_events, &a->rec, &a->store, &a->hal.storage,
			 mf_app_diag_next_ms(&a->diag, now) <= 1u ? mf_port_battery_mv() : 0,     /* the ADC is read once a minute, not on every frame */
			 a->dev.battery_pct, a->charging, mf_adv_phase_name(adv.phase));
	mf_wd_checkin(&a->wd, MF_WD_APP, a->hal.clock.mono_ms(a->hal.clock.ctx));     /* the pass ran to its end: the loop is alive (core/mf_watchdog.h) */
}

/* ---------------------------------------------------------------- the loop */

/* Milliseconds until the advertising schedule next changes what it asks of the radio. It follows elapsed seconds, so it is searched a
 * second at a time, ahead of now; the answer is kept until something that can change the schedule happens (adv_until). */
static uint64_t adv_change_at(const mf_app_t *a, uint64_t now)
{
	mf_adv_t cur = mf_dev_adv(&a->dev, now);

	for (uint32_t s = 1; s <= ADV_LOOKAHEAD_S; s++) {
		mf_adv_t nxt = mf_dev_adv(&a->dev, now + (uint64_t)s * 1000u);

		if (nxt.interval_ms != cur.interval_ms || nxt.phase != cur.phase) {
			return now + (uint64_t)s * 1000u;
		}
	}
	return now + (uint64_t)ADV_LOOKAHEAD_S * 1000u;
}

uint32_t mf_app_next_ms(mf_app_t *a)
{
	uint64_t now = a->hal.clock.mono_ms(a->hal.clock.ctx);
	uint64_t at = a->t_card + CARD_POLL_MS;

	if (a->t_power + POWER_POLL_MS < at) {
		at = a->t_power + POWER_POLL_MS;
	}
	if (now >= a->adv_until) {
		a->adv_until = adv_change_at(a, now);
	}
	if (a->adv_until < at) {
		at = a->adv_until;
	}
	if (a->frame_len > 0 && now + FRAME_RETRY_MS < at) {
		at = now + FRAME_RETRY_MS;          /* normally the link's "sent" callback wakes the loop first */
	}
	{
		uint32_t p = mf_pair_next_ms(&a->pair, now);     /* the hold's 5 and 10 second marks, the window's end, the reminder pulse */

		if (p != UINT32_MAX && now + p < at) {
			at = now + p;
		}
	}
	if (a->unpair_wanted && a->unpair_at < at) {
		at = a->unpair_at;
	}
	{
		if (!a->floor_done) {                                /* the moment this image's version becomes the floor */
			uint64_t t = a->floor_at > now ? a->floor_at : now;

			if (t < at) {
				at = t;
			}
		}
	}
	{
		uint32_t w = mf_update_next_ms(&a->upd, now);        /* the end of the Bluetooth update window */

		if (w != UINT32_MAX && now + w < at) {
			at = now + w;
		}
	}
	if (a->ms_on) {
		uint32_t s = mf_ms_next_ms(&a->ms, now);          /* the safety wake, or the next try to restart the microphone */

		if (s != UINT32_MAX && now + s < at) {
			at = now + s;
		}
	}
	if (a->po_wanted) {
		uint64_t due = a->po_started ? now + POWER_OFF_LOOK_MS : a->po_at;      /* the acknowledgement's grace time, then the button */

		if (due < at) {
			at = due;
		}
	}
	{
		uint32_t d = mf_app_diag_next_ms(&a->diag, now);     /* the logging mode's minute, only while it is on */

		if (d != UINT32_MAX && now + d < at) {
			at = now + d;
		}
	}
	return at <= now ? 1u : (uint32_t)(at - now);
}

void mf_app_wake_stats(const mf_app_t *a, mf_wake_stats_t *out)
{
	*out = a->wake;
}

void mf_app_run(mf_app_t *a)
{
	for (;;) {
		uint32_t bits;

		mf_app_poll(a);
		bits = mf_port_wait(mf_app_next_ms(a));
		a->wake.total++;
		a->wake.timer += bits == 0;
		a->wake.audio += (bits & MF_WAKE_AUDIO) != 0;
		a->wake.button += (bits & MF_WAKE_BUTTON) != 0;
		a->wake.ble += (bits & MF_WAKE_BLE) != 0;
	}
}
