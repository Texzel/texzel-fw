/*
 * Interfaces 5 and 6 on native_sim: a battery, a charger, a button and an LED that a test sets and reads.
 * The clock (interface 4) is the kernel's, the same file as on a board.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "mf_floor.h"
#include "mf_update.h"
#include "mf_zephyr.h"

static int battery = 100;
static bool charging_now;
static bool button;
static unsigned int pulses[3];

static int battery_pct(void *ctx)
{
	ARG_UNUSED(ctx);
	return battery;
}

static bool charging(void *ctx)
{
	ARG_UNUSED(ctx);
	return charging_now;
}

static unsigned int power_offs;
static bool power_off_on_release;

/* What a board's last step does (ports/zephyr/mf_indicators.c): look at the button, and arm the wake only when it is as the caller assumed.
 * Armed means a power off was taken; the application goes on running, as the tests need. */
static int power_off(void *ctx, bool wake_on_release)
{
	ARG_UNUSED(ctx);
	if (button != wake_on_release) {
		return -EAGAIN;
	}
	power_offs++;
	power_off_on_release = wake_on_release;
	return 0;
}

unsigned int mf_sim_power_offs(bool *wake_on_release)
{
	if (wake_on_release) {
		*wake_on_release = power_off_on_release;
	}
	return power_offs;
}

void mf_port_power_init(mf_power_t *p)
{
	p->ctx = NULL;
	p->battery_pct = battery_pct;
	p->charging = charging;
	p->power_off = power_off;
}

void mf_port_power_set_active(bool active)
{
	ARG_UNUSED(active);
}

/* The update doors: both exist here, the cable is in unless a test pulls it, and a restart into the bootloader is only counted. */
static bool usb_cable = true;
static bool usb_window_open;
static bool ble_window_open;

static bool update_usb_present(void *ctx)
{
	ARG_UNUSED(ctx);
	return usb_cable;
}

static void update_usb_window(void *ctx, bool open)
{
	ARG_UNUSED(ctx);
	usb_window_open = open;
	ble_window_open = false;
}

static void update_ble_window(void *ctx, bool open)
{
	ARG_UNUSED(ctx);
	ble_window_open = open;
	usb_window_open = false;                   /* one window, one door: the port closes the other transport (ports/zephyr/mf_update_port.c) */
}

/* The copy guard of a Standard CV1 and Clip: off unless a test turns it on. The stand in keeps the verdict that the application last gave. */
static bool guard_on;
static bool guard_battery_ok;

static void update_copy_allowed(void *ctx, bool battery_ok)
{
	ARG_UNUSED(ctx);
	guard_battery_ok = battery_ok;
}

void mf_sim_update_set_guard(bool on)
{
	guard_on = on;
}

bool mf_sim_update_guard_battery_ok(void)
{
	return guard_battery_ok;
}

/* The version floor: kept as the board port keeps it, and a test can offer the first chunk of an upload to the same check (core/mf_update.h). */
static char floor_ver[MF_VERSION_MAX] = CONFIG_MF_UPDATE_MIN_VERSION;

static void update_set_floor(void *ctx, const char *floor)
{
	ARG_UNUSED(ctx);
	snprintf(floor_ver, sizeof(floor_ver), "%s", floor);
}

const char *mf_sim_update_floor(void)
{
	return floor_ver;
}

int mf_sim_update_upload(const uint8_t *first_chunk, size_t len)
{
	return mf_update_copy_rc(mf_update_image_check(first_chunk, len, CONFIG_MF_FW_VERSION, floor_ver, CONFIG_MF_UPDATE_MIN_VERSION));
}

/* The hash gate (docs/ota-ble.md): the approved hash, a second slot in memory, and `image test` offered to the same decisions as the board port makes. */
static uint8_t approved_sha[32];
static bool approved;
static uint8_t slot[4096];
static size_t slot_len;

static void update_set_approved(void *ctx, const uint8_t *sha)
{
	ARG_UNUSED(ctx);
	approved = sha != NULL;
	if (sha) {
		memcpy(approved_sha, sha, sizeof(approved_sha));
	}
}

bool mf_sim_update_approved(void)
{
	return approved;
}

void mf_sim_update_slot(const uint8_t *image, size_t len)
{
	slot_len = MIN(len, sizeof(slot));
	memset(slot, 0xff, sizeof(slot));
	memcpy(slot, image, slot_len);
}

static int slot_read(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
	ARG_UNUSED(ctx);
	if (off + len > sizeof(slot)) {
		return -1;
	}
	memcpy(buf, slot + off, len);
	return 0;
}

int mf_sim_update_state_write(void)
{
	mf_update_refusal_t why;

	if (guard_on) {
		why = mf_update_copy_check(usb_cable, guard_battery_ok ? 100 : 0);
		if (why != MF_UPDATE_OK) {
			return mf_update_copy_rc(why);
		}
	}
	why = mf_update_slot_check(slot_read, NULL, sizeof(slot), approved ? approved_sha : NULL, CONFIG_MF_FW_VERSION, floor_ver, CONFIG_MF_UPDATE_MIN_VERSION);
	return mf_update_copy_rc(why);
}

/* The sim "runs" an image whose hash is 00 01 02 ... 1f (a test reads it back from the capability record). */
static const uint8_t sim_running_sha[32] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31};

void mf_port_update_init(mf_update_io_t *u)
{
	u->ctx = NULL;
	u->running_sha256 = sim_running_sha;
	u->set_floor = update_set_floor;
	u->set_approved = update_set_approved;
	u->usb_supported = true;
	u->ble_supported = true;
	u->usb_present = update_usb_present;
	u->usb_window = update_usb_window;
	u->ble_window = update_ble_window;
	if (guard_on) {
		u->copy_guard = true;
		u->copy_allowed = update_copy_allowed;
	}
}

void mf_sim_update_set_cable(bool in)
{
	usb_cable = in;
}

bool mf_sim_update_usb_open(void)
{
	return usb_window_open;
}

bool mf_sim_update_ble_open(void)
{
	return ble_window_open;
}

/* The update record (core/mf_floor.h) is the real one, in the settings over NVS (ports/zephyr/mf_kv.c). */
void mf_port_boot_init(mf_boot_io_t *b)
{
	memset(b, 0, sizeof(*b));
#ifdef CONFIG_MF_SETTINGS
	if (mf_port_bootkv_init(&b->kv) != 0) {
		memset(&b->kv, 0, sizeof(b->kv));
	}
#endif
}

void mf_sim_power_set(int pct, bool on_charger)
{
	battery = pct;
	charging_now = on_charger;
}

static int64_t pulse_at[3];

static void pulse(void *ctx, mf_pulse_t kind)
{
	ARG_UNUSED(ctx);
	if ((unsigned int)kind < ARRAY_SIZE(pulses)) {
		pulses[kind]++;
		pulse_at[kind] = k_uptime_get();
	}
}

int64_t mf_sim_pulse_at(mf_pulse_t kind)
{
	return (unsigned int)kind < ARRAY_SIZE(pulse_at) ? pulse_at[kind] : 0;
}

/* the sim counts each cue, and also counts the nearest pulse, so a test that watches pulses still sees what it saw before the cue table. */
static unsigned int cues[MF_CUE_COUNT];

static void cue(void *ctx, uint8_t kind)
{
	if (kind >= MF_CUE_COUNT) {
		return;
	}
	cues[kind]++;
	switch ((mf_cue_t)kind) {
	case MF_CUE_MEMO_START:
	case MF_CUE_DONE:
		pulse(ctx, MF_PULSE_SHORT);
		break;
	case MF_CUE_ASK_START:
	case MF_CUE_END_OF_TURN:
	case MF_CUE_CONVERSATION_OVER:
		pulse(ctx, MF_PULSE_DOUBLE);
		break;
	case MF_CUE_NOTHING_HEARD:
	case MF_CUE_ERROR:
	case MF_CUE_NOT_SENT:
		pulse(ctx, MF_PULSE_LONG);
		break;
	default:
		break;
	}
}

unsigned int mf_sim_cues(mf_cue_t kind)
{
	return (unsigned int)kind < ARRAY_SIZE(cues) ? cues[kind] : 0;
}

static bool button_down(void *ctx)
{
	ARG_UNUSED(ctx);
	return button;
}

static bool motion_pending;

static bool motion_poll(void *ctx)
{
	bool was = motion_pending;

	ARG_UNUSED(ctx);
	motion_pending = false;
	return was;
}

void mf_sim_motion(void)
{
	motion_pending = true;
	mf_port_wake(MF_WAKE_MOTION);     /* the interrupt of the sensor */
}

void mf_port_indicators_init(mf_indicators_t *i)
{
	i->ctx = NULL;
	i->pulse = pulse;
	i->cue = cue;
	i->button_down = button_down;
	i->motion = motion_poll;
}

void mf_sim_button_set(bool down)
{
	button = down;
	mf_port_wake(MF_WAKE_BUTTON);     /* the interrupt of a real button */
}

/* The simulated cell: 3.3 V empty to 4.15 V full, a straight line (the benchmark's battery drop in the simulator is a model, not a measure). */
int mf_port_battery_mv(void)
{
	return 3300 + battery * 85 / 10;
}

unsigned int mf_sim_pulses(mf_pulse_t kind)
{
	return (unsigned int)kind < ARRAY_SIZE(pulses) ? pulses[kind] : 0;
}
