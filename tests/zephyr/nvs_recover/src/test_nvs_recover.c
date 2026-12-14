/*
 * Zephyr commit fe111def (patches/zephyr/0004): NVS recovery must see a delete entry that is the last entry of a sector.
 *
 * The settings subsystem keeps the recording rules of ports/zephyr/mf_kv.c in NVS, and mf_kv_clear() is settings_delete(), which is two nvs_delete()
 * calls. A delete is an entry with no data (an ate with length 0), and the last free slot of a sector is reserved for it. If the power is lost while
 * the sector is closing, the close entry is torn, and the next boot finds the newest entry of that sector by walking it (nvs_recover_last_ate). Before
 * the fix the walk stopped one entry early, so that trailing delete was never seen and the value the delete had removed came back.
 *
 * The power loss is made on the flash simulator of native_sim: the sector is filled until one slot is left, the delete takes that slot, and a torn
 * close entry (the first half of an entry, as a flash that lost power in the middle of the write leaves it) is written to the end of the sector.
 * Nothing else is written (a real cut would have come before the first write to the next sector). Then NVS is mounted again.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/drivers/flash.h>
#include <zephyr/fs/nvs.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/ztest.h>

#define PART_ID     FIXED_PARTITION_ID(storage_partition)
#define SECTOR_SIZE 4096U
#define ATE_SIZE    8U /* the size of an NVS entry on a flash with a write block of 1 byte */

#define KEY_DELETED 1U
#define KEY_KEPT    2U

static struct nvs_fs fs;
static const struct flash_area *area;

static void mount_fs(void)
{
	memset(&fs, 0, sizeof(fs));
	fs.flash_device = flash_area_get_device(area);
	fs.offset = area->fa_off;
	fs.sector_size = SECTOR_SIZE;
	fs.sector_count = area->fa_size / SECTOR_SIZE;
	zassert_true(fs.sector_count >= 3, "the partition has room for a closed sector and an open one");
	zassert_ok(nvs_mount(&fs), "nvs_mount");
}

static void before(void *f)
{
	ARG_UNUSED(f);
	zassert_ok(flash_area_open(PART_ID, &area));
	zassert_ok(flash_area_erase(area, 0, area->fa_size));
}

static void after(void *f)
{
	ARG_UNUSED(f);
	flash_area_close(area);
}

ZTEST_SUITE(nvs_recover, NULL, NULL, before, after, NULL);

ZTEST(nvs_recover, test_a_delete_in_the_last_slot_survives_a_power_loss_while_the_sector_closes)
{
	uint64_t value = 0x1000;
	uint64_t got = 0;
	uint8_t first[16] = {0};
	uint8_t slot[ATE_SIZE];
	/* the first half of an entry: an id and an offset, and the rest still erased. Its checksum cannot match. */
	const uint8_t torn[4] = {0xff, 0xff, 0x00, 0x00};
	size_t first_len;

	mount_fs();

	/* The value that is deleted later, then values of the other key (8 bytes of data and an entry each) until one slot is left in the sector. The first
	 * value is 8 or 16 bytes long, so that what is left of the sector after it is a whole number of those. */
	first_len = (((fs.ate_wra - fs.data_wra) - ATE_SIZE - 8) % (8 + ATE_SIZE) == 0) ? 8 : 16;
	zassert_equal(nvs_write(&fs, KEY_DELETED, first, first_len), first_len);
	while ((fs.ate_wra - fs.data_wra) >= 2 * ATE_SIZE) {
		value++;
		zassert_equal(nvs_write(&fs, KEY_KEPT, &value, sizeof(value)), sizeof(value));
	}
	zassert_equal(fs.ate_wra, fs.data_wra, "one slot is left, the one that is reserved for a delete");
	zassert_equal(fs.ate_wra >> 16, 0, "still the first sector");

	zassert_ok(nvs_delete(&fs, KEY_DELETED));
	zassert_equal(nvs_read(&fs, KEY_DELETED, &got, sizeof(got)), -ENOENT, "deleted");

	/* the sector has not been closed yet: its last slot is erased. The power loss is in the close: the first half of the close entry is there. */
	zassert_ok(flash_area_read(area, SECTOR_SIZE - ATE_SIZE, slot, sizeof(slot)));
	for (size_t i = 0; i < sizeof(slot); i++) {
		zassert_equal(slot[i], 0xff, "the close entry is not written yet");
	}
	zassert_ok(flash_area_write(area, SECTOR_SIZE - ATE_SIZE, torn, sizeof(torn)));

	/* the next boot */
	mount_fs();

	got = 0;
	zassert_equal(nvs_read(&fs, KEY_DELETED, &got, sizeof(got)), -ENOENT, "the deleted key stays deleted (read back %llx)", (unsigned long long)got);
	zassert_equal(nvs_read(&fs, KEY_KEPT, &got, sizeof(got)), sizeof(got), "the other key is still there");
	zassert_equal(got, value, "with its newest value");

	/* and the file system still takes writes, and the deleted key stays deleted after them */
	value++;
	zassert_equal(nvs_write(&fs, KEY_KEPT, &value, sizeof(value)), sizeof(value));
	zassert_equal(nvs_read(&fs, KEY_DELETED, &got, sizeof(got)), -ENOENT, "still deleted after the next write");
}

ZTEST(nvs_recover, test_without_a_power_loss_the_deleted_key_is_deleted_after_a_restart)
{
	uint64_t value = 0x2000;
	uint64_t got = 0;

	mount_fs();
	zassert_equal(nvs_write(&fs, KEY_DELETED, &value, sizeof(value)), sizeof(value));
	zassert_equal(nvs_write(&fs, KEY_KEPT, &value, sizeof(value)), sizeof(value));
	zassert_ok(nvs_delete(&fs, KEY_DELETED));

	mount_fs();
	zassert_equal(nvs_read(&fs, KEY_DELETED, &got, sizeof(got)), -ENOENT);
	zassert_equal(nvs_read(&fs, KEY_KEPT, &got, sizeof(got)), sizeof(got));
}
