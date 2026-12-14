/* Fills the interface tables for this image. Which backend each one is was decided at build time (ports/zephyr/Kconfig).
 *
 * The application starts them one by one (app/src/mf_app.c) so that a part that fails or hangs does not take Bluetooth down with it (docs/safe-mode.md):
 * mf_port_hal_init_early gives the interfaces that cannot fail, then the application starts Bluetooth, the card, the microphone, and puts the stand ins below in the place of a
 * part that did not start. mf_port_hal_init does all of it in the old order and stops at the first failure: the port tests use it. */
#include <string.h>

#include <zephyr/devicetree.h>
#include <zephyr/device.h>
#include <zephyr/pm/device.h>

#include "mf_zephyr.h"

/* The XIAO nRF52840's P25Q16H flash (node label p25q16h) draws about 10 uA unless the driver puts it in deep power down; we never use it,
 * so it is suspended once at start (zephyr issue 109277). Only with CONFIG_PM_DEVICE, which gives the driver
 * its suspend action. */
#if DT_NODE_EXISTS(DT_NODELABEL(p25q16h)) && defined(CONFIG_PM_DEVICE)
static void suspend_unused_flash(void)
{
	const struct device *flash = DEVICE_DT_GET(DT_NODELABEL(p25q16h));

	if (device_is_ready(flash)) {
		(void)pm_device_action_run(flash, PM_DEVICE_ACTION_SUSPEND);
	}
}
#else
static void suspend_unused_flash(void)
{
}
#endif

/* A card that is not there. present() says so, and every access says -ENODEV, which the core already knows from a card that was pulled out. */
static uint64_t no_sectors(void *ctx)
{
	ARG_UNUSED(ctx);
	return 0;
}

static int no_read(void *ctx, uint64_t sector, void *buf, uint32_t sectors)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(sector);
	ARG_UNUSED(buf);
	ARG_UNUSED(sectors);
	return -ENODEV;
}

static int no_write(void *ctx, uint64_t sector, const void *buf, uint32_t sectors)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(sector);
	ARG_UNUSED(buf);
	ARG_UNUSED(sectors);
	return -ENODEV;
}

static int no_sync(void *ctx)
{
	ARG_UNUSED(ctx);
	return -ENODEV;
}

static int no_card(void *ctx)
{
	ARG_UNUSED(ctx);
	return 0;
}

void mf_port_storage_stub(mf_storage_t *s)
{
	memset(s, 0, sizeof(*s));
	s->sector_count = no_sectors;
	s->read = no_read;
	s->write = no_write;
	s->sync = no_sync;
	s->present = no_card;
}

static int no_frame(void *ctx, int16_t *pcm)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(pcm);
	return 0;
}

void mf_port_audio_stub(mf_audio_t *a)
{
	memset(a, 0, sizeof(*a));
	a->read_frame = no_frame;
}

void mf_port_hal_init_early(mf_hal_t *hal)
{
	suspend_unused_flash();
	memset(hal, 0, sizeof(*hal));
	mf_port_clock_init(&hal->clock);
	mf_port_power_init(&hal->power);
	mf_port_indicators_init(&hal->ind);
	mf_port_update_init(&hal->update);
	mf_port_boot_init(&hal->boot);
	mf_port_wdt_init(&hal->wdt);
}

void mf_port_hal_init_kv(mf_hal_t *hal)
{
#ifdef CONFIG_MF_SIM
	mf_sim_before_kv();
#endif
#ifdef CONFIG_MF_SETTINGS
	if (mf_port_kv_init(&hal->kv) != 0) {
		memset(&hal->kv, 0, sizeof(hal->kv));
	}
#endif
#ifdef CONFIG_MF_SEAL
	/* Without the crypto or the place to keep the keys, the recorder cannot be enrolled and runs as before: both tables stay empty. */
	if (mf_port_crypto_init(&hal->crypto) != 0 || mf_port_seckv_init(&hal->seckv) != 0) {
		memset(&hal->crypto, 0, sizeof(hal->crypto));
		memset(&hal->seckv, 0, sizeof(hal->seckv));
	}
#endif
}

int mf_port_hal_init(mf_hal_t *hal)
{
	int rc;

	mf_port_hal_init_early(hal);
	rc = mf_port_storage_init(&hal->storage);
	if (rc != 0) {
		return rc;
	}
	rc = mf_port_audio_init(&hal->audio);
	if (rc != 0) {
		return rc;
	}
	rc = mf_port_ble_init(&hal->ble);
	if (rc != 0) {
		return rc;
	}
	mf_port_hal_init_kv(hal);
	return 0;
}
