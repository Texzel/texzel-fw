/*
 * Interface 1 on a board: the card through Zephyr's disk access API (a microSD slot on SPI or SDMMC, or SD NAND).
 *
 * The card can be missing or pulled at any time (the Audio BFF has no detect line), so nothing here assumes it is up: an access that
 * finds the disk down tries to bring it up first, and a failed access marks it down so the next one starts again. The core's
 * mf_store_poll_card() does the rest (it remounts, logs the gap and reports a blank or foreign card).
 */
#include <errno.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/disk_access.h>

#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_storage, LOG_LEVEL_INF);

#define USER_NODE DT_PATH(zephyr_user)
#define HAS_DETECT DT_NODE_HAS_PROP(USER_NODE, card_detect_gpios)

#define HAS_RAIL DT_NODE_HAS_PROP(USER_NODE, sd_supply)

struct disk {
	const char *name;
	bool up;
	bool asleep;                  /* the card's supply was cut by power(false); the next access raises it and starts the card from cold */
	uint64_t sectors;
	struct k_mutex lock;
#if HAS_DETECT
	struct gpio_dt_spec detect;
#endif
};

static struct disk disk = {
	.name = CONFIG_MF_DISK_NAME,
#if HAS_DETECT
	.detect = GPIO_DT_SPEC_GET(USER_NODE, card_detect_gpios),
#endif
};

static void down(struct disk *d)
{
	d->up = false;
	d->sectors = 0;
}

#if HAS_RAIL
static const struct device *rail(void)
{
	return DEVICE_DT_GET(DT_PHANDLE(DT_PATH(zephyr_user), sd_supply));
}
#endif

/* Brings the disk up when it is not. Returns 0 when it is ready. Call with the lock held. */
static int ensure(struct disk *d)
{
	uint32_t count = 0, size = 0;

	if (d->up) {
		return 0;
	}
#if HAS_RAIL
	if (d->asleep) {
		/* the supply was cut: raise it (the regulator driver waits its start up time), then the card is initialised from cold below */
		if (regulator_enable(rail()) != 0) {
			LOG_ERR("the card's supply did not come back");
			return -EIO;
		}
		d->asleep = false;
		LOG_INF("card supply on");
	}
#endif
	if (disk_access_init(d->name) != 0 || disk_access_status(d->name) != DISK_STATUS_OK) {
		return -EIO;
	}
	if (disk_access_ioctl(d->name, DISK_IOCTL_GET_SECTOR_COUNT, &count) != 0 ||
	    disk_access_ioctl(d->name, DISK_IOCTL_GET_SECTOR_SIZE, &size) != 0 || size != MF_SECTOR || count == 0) {
		LOG_ERR("card is %u sectors of %u bytes: the ring wants 512", count, size);
		return -ENOTSUP;
	}
	d->sectors = count;
	d->up = true;
	LOG_INF("card up, %u sectors", count);
	return 0;
}

static uint64_t sector_count(void *ctx)
{
	struct disk *d = ctx;
	uint64_t n;

	k_mutex_lock(&d->lock, K_FOREVER);
	(void)ensure(d);
	n = d->sectors;
	k_mutex_unlock(&d->lock);
	return n;
}

static int do_read(void *ctx, uint64_t sector, void *buf, uint32_t sectors)
{
	struct disk *d = ctx;
	int rc = ensure(d);

	if (rc == 0 && disk_access_read(d->name, buf, (uint32_t)sector, sectors) != 0) {
		down(d);
		rc = -EIO;
	}
	return rc;
}

static int do_write(void *ctx, uint64_t sector, const void *buf, uint32_t sectors)
{
	struct disk *d = ctx;
	int rc = ensure(d);

	if (rc == 0 && disk_access_write(d->name, buf, (uint32_t)sector, sectors) != 0) {
		down(d);
		rc = -EIO;
	}
	return rc;
}

static int locked(void *ctx, uint64_t sector, void *rbuf, const void *wbuf, uint32_t sectors)
{
	struct disk *d = ctx;
	int rc;

	if (sector + sectors > UINT32_MAX) {
		return -EINVAL;
	}
	k_mutex_lock(&d->lock, K_FOREVER);
	rc = wbuf ? do_write(ctx, sector, wbuf, sectors) : do_read(ctx, sector, rbuf, sectors);
	k_mutex_unlock(&d->lock);
	return rc;
}

static int read_sectors(void *ctx, uint64_t sector, void *buf, uint32_t sectors)
{
	return locked(ctx, sector, buf, NULL, sectors);
}

static int write_sectors(void *ctx, uint64_t sector, const void *buf, uint32_t sectors)
{
	return locked(ctx, sector, NULL, buf, sectors);
}

static int sync_card(void *ctx)
{
	struct disk *d = ctx;
	int rc;

	k_mutex_lock(&d->lock, K_FOREVER);
	rc = ensure(d);
	if (rc == 0 && disk_access_ioctl(d->name, DISK_IOCTL_CTRL_SYNC, NULL) != 0) {
		down(d);
		rc = -EIO;
	}
	k_mutex_unlock(&d->lock);
	return rc;
}

#if HAS_RAIL
/* power(false): the card is told to stop (deinit), the disk is marked down and the supply is cut. power(true): wake on purpose, the same
 * path an access takes. Both repeat harmlessly. The core calls power(false) only with nothing open and everything synced. */
static int card_power(void *ctx, bool on)
{
	struct disk *d = ctx;
	int rc = 0;

	k_mutex_lock(&d->lock, K_FOREVER);
	if (on) {
		rc = ensure(d);
	} else if (!d->asleep) {
		if (d->up) {
			(void)disk_access_ioctl(d->name, DISK_IOCTL_CTRL_DEINIT, NULL);
		}
		down(d);
		rc = regulator_disable(rail());
		if (rc == 0) {
			d->asleep = true;
			LOG_INF("card supply off");
		}
	}
	k_mutex_unlock(&d->lock);
	return rc;
}
#endif

#if HAS_DETECT
static int present(void *ctx)
{
	struct disk *d = ctx;
	int v = gpio_pin_get_dt(&d->detect);

	if (v == 0) {                 /* the card left: the next access starts from a cold disk */
		k_mutex_lock(&d->lock, K_FOREVER);
		down(d);
		k_mutex_unlock(&d->lock);
	}
	return v > 0 ? 1 : 0;
}
#endif

int mf_port_storage_init(mf_storage_t *s)
{
	k_mutex_init(&disk.lock);
#if HAS_RAIL
	/* the card's own rail (the Clip: nPM1300 LDO2, off at boot). Switched on once here. It is cut again only by power(false) (the
	 * core does that when the recorder is idle) and raised by the next access, so enables and disables stay paired. */
	if (!device_is_ready(rail()) || regulator_enable(rail()) != 0) {
		LOG_ERR("the card's supply did not come up");
		return -ENODEV;
	}
	s->power = card_power;
#else
	s->power = NULL;
#endif
#if HAS_DETECT
	if (!gpio_is_ready_dt(&disk.detect) || gpio_pin_configure_dt(&disk.detect, GPIO_INPUT) != 0) {
		return -ENODEV;
	}
	s->present = present;
#else
	s->present = NULL;
#endif
	s->ctx = &disk;
	s->sector_count = sector_count;
	s->read = read_sectors;
	s->write = write_sectors;
	s->sync = sync_card;
	return 0;
}
