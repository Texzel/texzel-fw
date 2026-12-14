/*
 * Interface 11 on a board: the hardware watchdog (core/mf_watchdog.h, docs/watchdog.md).
 *
 *   nRF52840, nRF5340   the nRF WDT (`nordic,nrf-wdt`, node label wdt0): runs in sleep, paused while a debugger halts the core, stops in System OFF.
 *   ESP32-S3            the timer group watchdog MWDT0 (`espressif,esp32-watchdog`, alias watchdog0), the one ESP-IDF calls the task watchdog. It resets the whole chip.
 *
 * Zephyr's watchdog API is the same for both: one channel, a window of 0 to `timeout_ms`, reset the SoC at the end of it.
 *
 * The reset cause is read once from hwinfo and cleared (the nRF's cause bits are sticky: a later reset adds to them). The retained record is 8 bytes of
 * `noinit` RAM, which neither a watchdog reset nor a software reset clears on any of these chips.
 *
 * The microphone reader thread's liveness is in mf_wd_audio.c.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/fatal.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/reboot.h>

#include "mf_safe.h"
#include "mf_watchdog.h"
#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_wdt, LOG_LEVEL_INF);

/* ---------------------------------------------------------------- the crash note (core/mf_safe.h, docs/safe-mode.md) */

/* RAM that no reset clears (a watchdog reset, a software reset and the reset pin leave it, on every chip we build for). After a power up it holds anything: the record has a marker and
 * a check, and a record that does not check out counts as none.
 *
 * Where it lies depends on the loader in front of the image (docs/safe-mode.md):
 *   CV1 and Clip   The stock MCUboot fills a 256 KB RAM array with 0xFF at every reset, over where a noinit variable lands. The note and the watchdog record are in the reserved area
 *                  of the board's one zephyr,memory-region node (CV1 0x2006f000, the retained RAM node of the board file; Clip 0x2006d000, boards/respeaker_clip/mf.overlay), which the
 *                  loader does not write and the application's linker does not use.
 *   Other boards   A plain noinit variable in the application's own RAM. The UF2 bootloader of the DK1 and DK2 and the ESP-IDF second stage loader of the ESP32-S3 do not copy a
 *                  RAM array over the image, and no source here says that they write there. This is not proven: only a check on a board settles it.
 * A board that needs the area and has no node does not build (CONFIG_MF_NOTE_FIXED_RAM). */
#ifdef CONFIG_MF_NOTE_FIXED_RAM
#if !DT_HAS_COMPAT_STATUS_OKAY(zephyr_memory_region)
#error "CONFIG_MF_NOTE_FIXED_RAM needs a devicetree node with a zephyr,memory-region: the crash note would land in RAM that the stock loader fills"
#endif
BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zephyr_memory_region) == 1, "the note area is the one zephyr,memory-region node of the board");
#define NOTE_RAM DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_memory_region)
#define NOTE_ATTR __attribute__((section(DT_PROP(NOTE_RAM, zephyr_memory_region))))
BUILD_ASSERT(DT_REG_SIZE(NOTE_RAM) >= MF_CRASH_RET_LEN + MF_WD_RET_LEN + 8, "the note area is too small for the crash note and the watchdog record");
#else
#define NOTE_ATTR __noinit
#endif
static uint8_t crash_ram[MF_CRASH_RET_LEN] NOTE_ATTR;
static uint32_t crash_image;

static uint8_t *crash_bytes(void *ctx)
{
	ARG_UNUSED(ctx);
	return crash_ram;
}

void mf_port_crash_set_image(uint32_t image)
{
	crash_image = image;
}

/* The threads are compared by address (mf_port_task_set). Thread names would need CONFIG_THREAD_NAME, which adds a name buffer to every thread of the image. */
static uint8_t task_code(void)
{
	return mf_safe_task(mf_port_task_ids(), (uintptr_t)k_current_get(), k_is_in_isr());
}

void mf_port_crash_fault(uint32_t pc)
{
	mf_crash_t r;

	if (crash_image == 0) {                                  /* the start has not got as far as knowing which image this is: there is nothing to write under */
		return;
	}
	(void)mf_safe_ret_load(crash_ram, crash_image, &r);
	mf_safe_announce(&r, MF_CRASH_FAULT, task_code(), 0, pc, (uint64_t)k_uptime_get());
	mf_crash_encode(&r, crash_ram);
}

static void restart_chip(void *ctx)
{
	ARG_UNUSED(ctx);
	sys_reboot(SYS_REBOOT_COLD);
}

/* A fault used to halt the core until the watchdog ran out, 20 s later (or for ever, with no watchdog). Now the note is written and the chip restarts at once. A bench build
 * (CONFIG_MF_WATCHDOG off) keeps the halt: a person with a debugger wants the core where it stopped. */
#if defined(CONFIG_MF_WATCHDOG) && !defined(CONFIG_RESET_ON_FATAL_ERROR)
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
	uint32_t pc = 0;

	ARG_UNUSED(reason);
#ifdef CONFIG_CPU_CORTEX_M
	if (esf != NULL) {
		pc = esf->basic.pc;
	}
#else
	ARG_UNUSED(esf);
#endif
	mf_port_crash_fault(pc);
	LOG_PANIC();
	LOG_ERR("fatal error, restarting");
	sys_reboot(SYS_REBOOT_COLD);
	CODE_UNREACHABLE;
}
#endif

#if DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(watchdog0))
#define WDT_NODE DT_ALIAS(watchdog0)
#elif DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(wdt0))
#define WDT_NODE DT_NODELABEL(wdt0)
#endif

#if defined(WDT_NODE) && defined(CONFIG_WATCHDOG)

static const struct device *const wdt = DEVICE_DT_GET(WDT_NODE);
static int channel = -1;
static uint8_t retained_ram[MF_WD_RET_LEN] NOTE_ATTR;

static int wdt_start(void *ctx, uint32_t timeout_ms)
{
	struct wdt_timeout_cfg cfg = {
		.window = {.min = 0, .max = timeout_ms},
		.flags = WDT_FLAG_RESET_SOC,
	};
	int rc;

	ARG_UNUSED(ctx);
	if (!device_is_ready(wdt)) {
		return -ENODEV;
	}
	channel = wdt_install_timeout(wdt, &cfg);
	if (channel < 0) {
		return channel;
	}
	rc = wdt_setup(wdt, WDT_OPT_PAUSE_HALTED_BY_DBG);
	if (rc != 0) {
		channel = -1;
	}
	return rc;
}

static void wdt_kick(void *ctx)
{
	ARG_UNUSED(ctx);
	if (channel >= 0) {
		(void)wdt_feed(wdt, channel);
	}
}

static mf_reset_t wdt_cause(void *ctx)
{
	uint32_t cause = 0;

	ARG_UNUSED(ctx);
	if (hwinfo_get_reset_cause(&cause) != 0) {
		return MF_RESET_NONE;
	}
	(void)hwinfo_clear_reset_cause();
	if (cause & RESET_WATCHDOG) {
		return MF_RESET_WATCHDOG;
	}
	if (cause & RESET_CPU_LOCKUP) {
		return MF_RESET_LOCKUP;
	}
	if (cause & RESET_BROWNOUT) {
		return MF_RESET_BROWNOUT;
	}
	if (cause & RESET_POR) {
		return MF_RESET_POWER;
	}
	if (cause & RESET_SOFTWARE) {
		return MF_RESET_SOFTWARE;
	}
	if (cause & RESET_PIN) {
		return MF_RESET_PIN;
	}
	if (cause & RESET_LOW_POWER_WAKE) {                     /* a wake from the off state (the button, the charger) */
		return MF_RESET_WAKE;
	}
	return cause ? MF_RESET_OTHER : MF_RESET_NONE;
}

static uint8_t *wdt_retained(void *ctx)
{
	ARG_UNUSED(ctx);
	return retained_ram;
}

void mf_port_wdt_init(mf_wdt_t *w)
{
	memset(w, 0, sizeof(*w));
#ifdef CONFIG_MF_WATCHDOG
	w->supported = true;
	w->start = wdt_start;
	w->feed = wdt_kick;
#endif
	w->cause = wdt_cause;                                  /* the cause is reported with the watchdog off, too */
	w->retained = wdt_retained;
	w->retained_crash = crash_bytes;
	w->restart = restart_chip;
}

#else /* no watchdog node on this board: the image runs with none */

void mf_port_wdt_init(mf_wdt_t *w)
{
	memset(w, 0, sizeof(*w));
	w->retained_crash = crash_bytes;                       /* a fault is still noted and counted: the count needs a restart, which the fatal error handler makes */
	w->restart = restart_chip;
}

#endif
