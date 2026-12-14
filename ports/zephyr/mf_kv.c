/*
 * Interface 7 on a board (optional): the recording rules that survive a reboot, in Zephyr's settings subsystem over NVS.
 *
 * One setting, "texzel/rules", holds the blob of core/mf_settings.h. NVS writes a new record before it retires the old one, so a power loss
 * during a write leaves the previous rules readable. The partition is the board's `storage_partition` (a Nordic board with the
 * partition manager gets `settings_storage`), 8 KB or more; ports/zephyr/Kconfig lists what the build needs.
 *
 * A recorder flashed before the rename holds the rules under another subtree name (LEGACY_SUBTREE, written as bytes). The first read that finds
 * nothing under the new key looks under the old one once: it writes the value under the new key, then deletes the old key (the test is
 * tests/zephyr/kv_migrate). A power loss between the two leaves both, and the new key is read first, so nothing is lost.
 *
 * Sealed audio keeps a second blob in the same way, "texzel/sec": the server and phone keys and the replay counters (core/mf_sec.h). It has no legacy
 * name to move.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/settings/settings.h>

#include "mf_zephyr.h"

#define SUBTREE "texzel"
#define NAME "rules"
#define SEC_NAME "sec"
#define BOOT_NAME "boot"
#define KEY SUBTREE "/" NAME
#define SEC_KEY SUBTREE "/" SEC_NAME
#define BOOT_KEY SUBTREE "/" BOOT_NAME

/* legacy value, see the comment at the top of this file: the subtree name a recorder flashed before the rename holds the rules under */
static const char LEGACY_SUBTREE[] = {0x6d, 0x65, 0x6d, 0x72, 0x69, 0x69, 0x00};

struct load {
	uint8_t *buf;
	size_t cap;
	int len;
	const char *name;
};

static int load_cb(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg, void *param)
{
	struct load *l = param;

	if (strcmp(key, l->name) != 0) {
		return 0;
	}
	if (len > l->cap) {
		l->len = -E2BIG;
		return 0;
	}
	l->len = (int)read_cb(cb_arg, l->buf, len);
	return 0;
}

static void legacy_key(char *out, size_t cap)
{
	(void)snprintf(out, cap, "%s/%s", LEGACY_SUBTREE, NAME);
}

/* The rules of a recorder flashed before the rename, moved to the new key. The length, or -ENOENT when there is nothing to move. */
static int migrate_legacy(uint8_t *buf, size_t cap)
{
	struct load l = {.buf = buf, .cap = cap, .len = -ENOENT, .name = NAME};
	char key[sizeof(LEGACY_SUBTREE) + sizeof("/" NAME)];
	int rc = settings_load_subtree_direct(LEGACY_SUBTREE, load_cb, &l);

	if (rc < 0) {
		return rc;
	}
	if (l.len < 0) {
		return l.len;
	}
	if (settings_save_one(KEY, buf, l.len) != 0) {
		return l.len;         /* the value is still the owner's rules; the move is tried again at the next start */
	}
	legacy_key(key, sizeof(key));
	(void)settings_delete(key);
	return l.len;
}

/* `ctx` is NULL for the recording rules, the address of SEC_KEY for the keys and the address of boot_tag for the record of the last update. */
static const char boot_tag = 'b';

static bool is_rules(void *ctx)
{
	return ctx == NULL;
}

static const char *name_of(void *ctx)
{
	return is_rules(ctx) ? NAME : ctx == (void *)&boot_tag ? BOOT_NAME : SEC_NAME;
}

static const char *key_of(void *ctx)
{
	return is_rules(ctx) ? KEY : ctx == (void *)&boot_tag ? BOOT_KEY : SEC_KEY;
}

static int kv_read(void *ctx, uint8_t *buf, size_t cap)
{
	struct load l = {.buf = buf, .cap = cap, .len = -ENOENT, .name = name_of(ctx)};
	int rc;

	rc = settings_load_subtree_direct(SUBTREE, load_cb, &l);
	if (rc < 0) {
		return rc;
	}
	if (!is_rules(ctx)) {
		return l.len;
	}
	return l.len == -ENOENT ? migrate_legacy(buf, cap) : l.len;
}

static int kv_write(void *ctx, const uint8_t *buf, size_t len)
{
	return settings_save_one(key_of(ctx), buf, len);
}

static int kv_erase(void *ctx)
{
	char key[sizeof(LEGACY_SUBTREE) + sizeof("/" NAME)];
	int rc = settings_delete(key_of(ctx));

	if (!is_rules(ctx)) {
		return rc;
	}
	legacy_key(key, sizeof(key));
	(void)settings_delete(key);   /* a copy that was never moved must not come back after a factory reset */
	return rc;
}

int mf_port_kv_init(mf_kv_t *kv)
{
	int rc = settings_subsys_init();

	if (rc != 0) {
		return rc;                    /* the caller leaves the table empty: the device starts from its defaults */
	}
	kv->ctx = NULL;
	kv->read = kv_read;
	kv->write = kv_write;
	kv->erase = kv_erase;
	return 0;
}

int mf_port_seckv_init(mf_kv_t *kv)
{
	int rc = settings_subsys_init();

	if (rc != 0) {
		return rc;
	}
	kv->ctx = (void *)SEC_KEY;         /* any non NULL value: it picks the other blob */
	kv->read = kv_read;
	kv->write = kv_write;
	kv->erase = kv_erase;
	return 0;
}

/* The third blob, "texzel/boot": the update record and the version floor (core/mf_floor.h). It is written by a trial image and read by the next one, so it lives in the
 * settings partition, which an image swap does not touch. */
int mf_port_bootkv_init(mf_kv_t *kv)
{
	int rc = settings_subsys_init();

	if (rc != 0) {
		return rc;
	}
	kv->ctx = (void *)&boot_tag;
	kv->read = kv_read;
	kv->write = kv_write;
	kv->erase = kv_erase;
	return 0;
}
