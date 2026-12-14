/*
 * Interface 1 on native_sim: a card that is a file on the host.
 *
 *   --card=<path>        the file (Kconfig MF_SIM_CARD_PATH by default)
 *   --card_sectors=<n>   its size in 512 byte sectors (default 262144, 128 MB); an existing file of another size is resized
 *   --card_rm            delete the file when the run ends
 *   --card_fresh         empty the file first, so the card starts blank (Kconfig MF_SIM_CARD_FRESH does both, for the tests)
 *
 * The file keeps its contents between runs, so a second run mounts what the first one wrote: that is how the tests check that a ring
 * survives a restart. A write is in the file at once and sync() is fsync().
 */
#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "cmdline.h"
#include "mf_sim_host.h"
#include "mf_zephyr.h"
#include "soc.h"

LOG_MODULE_REGISTER(mf_sim_card, LOG_LEVEL_INF);

#define DEFAULT_SECTORS 262144u

static char *card_path = CONFIG_MF_SIM_CARD_PATH;
static unsigned int card_sectors = DEFAULT_SECTORS;
static bool card_rm;
static bool card_fresh;
static int card_fd = -1;

static bool rail_on = true;
static uint32_t rail_downs, rail_colds;

/* what the Zephyr disk port does on the Clip: an access that finds the supply off raises it and starts the card from cold */
static void wake(void)
{
	if (IS_ENABLED(CONFIG_MF_SIM_CARD_RAIL) && !rail_on) {
		rail_on = true;
		rail_colds++;
	}
}

static int card_power(void *ctx, bool on)
{
	ARG_UNUSED(ctx);
	if (on) {
		wake();
	} else if (rail_on) {
		rail_on = false;
		rail_downs++;
	}
	return 0;
}

void mf_sim_card_rail_stats(uint32_t *downs, uint32_t *colds, bool *on)
{
	*downs = rail_downs;
	*colds = rail_colds;
	*on = rail_on;
}

static uint64_t sector_count(void *ctx)
{
	ARG_UNUSED(ctx);
	wake();
	return card_fd >= 0 ? card_sectors : 0;
}

static int read_sectors(void *ctx, uint64_t sector, void *buf, uint32_t sectors)
{
	ARG_UNUSED(ctx);
	wake();
	if (card_fd < 0 || sector + sectors > card_sectors) {
		return -EIO;
	}
	return mf_host_card_read(card_fd, sector, buf, sectors);
}

static int write_sectors(void *ctx, uint64_t sector, const void *buf, uint32_t sectors)
{
	ARG_UNUSED(ctx);
	wake();
	if (card_fd < 0 || sector + sectors > card_sectors) {
		return -EIO;
	}
	return mf_host_card_write(card_fd, sector, buf, sectors);
}

static int sync_card(void *ctx)
{
	ARG_UNUSED(ctx);
	wake();
	return card_fd >= 0 ? mf_host_card_sync(card_fd) : -EIO;
}

static bool fail_init;
static unsigned int inits;

void mf_sim_storage_fail_init(bool on)
{
	fail_init = on;
}

unsigned int mf_sim_storage_inits(void)
{
	return inits;
}

int mf_port_storage_init(mf_storage_t *s)
{
	inits++;
	if (fail_init) {                          /* the card's supply that does not come up */
		return -ENODEV;
	}
	/* The command line parser resets an option it does not find to "empty" (a string to NULL, a number to its largest value). */
	if (card_path == NULL || card_path[0] == '\0') {
		card_path = CONFIG_MF_SIM_CARD_PATH;
	}
	if (card_sectors == 0 || card_sectors == UINT32_MAX) {
		card_sectors = DEFAULT_SECTORS;
	}
	if (IS_ENABLED(CONFIG_MF_SIM_CARD_FRESH)) {
		card_fresh = true;
		card_rm = true;
	}
	if (card_fd < 0) {            /* a restart of the application inside one run keeps the same card */
		card_fd = mf_host_card_open(card_path, card_sectors, card_fresh);
	}
	if (card_fd < 0) {
		return -ENODEV;
	}
	LOG_INF("card file %s, %u sectors", card_path, card_sectors);
	s->ctx = NULL;
	s->sector_count = sector_count;
	s->read = read_sectors;
	s->write = write_sectors;
	s->sync = sync_card;
	s->present = NULL;
	s->power = IS_ENABLED(CONFIG_MF_SIM_CARD_RAIL) ? card_power : NULL;
	rail_on = true;
	return 0;
}

static void card_options(void)
{
	static struct args_struct_t opts[] = {
		{.option = "card", .name = "path", .type = 's', .dest = (void *)&card_path, .descript = "File that is the card"},
		{.option = "card_sectors", .name = "n", .type = 'u', .dest = (void *)&card_sectors,
		 .descript = "Size of the card in 512 byte sectors, default 262144"},
		{.is_switch = true, .option = "card_rm", .type = 'b', .dest = (void *)&card_rm,
		 .descript = "Delete the card file when the run ends"},
		{.is_switch = true, .option = "card_fresh", .type = 'b', .dest = (void *)&card_fresh,
		 .descript = "Start with a blank card: empty the file first"},
		ARG_TABLE_ENDMARKER,
	};

	native_add_command_line_opts(opts);
}

static void card_cleanup(void)
{
	mf_host_card_close(card_fd, card_path, card_rm);
	card_fd = -1;
}

NATIVE_TASK(card_options, PRE_BOOT_1, 1);
NATIVE_TASK(card_cleanup, ON_EXIT, 1);
