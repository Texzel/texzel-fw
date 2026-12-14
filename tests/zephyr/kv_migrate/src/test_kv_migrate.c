/*
 * the recording rules of a recorder flashed before the rename are moved to the new settings key once (ports/zephyr/mf_kv.c).
 *
 * The fixture is made the way such a recorder holds its rules: a blob under the old subtree name, which is written here as bytes. The test reads
 * through the same table the application reads through (mf_port_kv_init), and looks at the settings directly to see which keys exist.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "mf_zephyr.h"

/* legacy value, see ports/zephyr/mf_kv.c */
static const char LEGACY_SUBTREE[] = {0x6d, 0x65, 0x6d, 0x72, 0x69, 0x69, 0x00};
#define NEW_SUBTREE "texzel"

static mf_kv_t kv;

static void key_of(char *out, size_t cap, const char *subtree)
{
	(void)snprintf(out, cap, "%s/rules", subtree);
}

struct seen {
	uint8_t buf[64];
	int len;
};

static int seen_cb(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg, void *param)
{
	struct seen *s = param;

	if (strcmp(key, "rules") == 0) {
		s->len = (int)read_cb(cb_arg, s->buf, MIN(len, sizeof(s->buf)));
	}
	return 0;
}

/* What is stored under a subtree: the length, or -ENOENT. */
static int stored(const char *subtree, uint8_t *out)
{
	struct seen s = {.len = -ENOENT};

	zassert_ok(settings_load_subtree_direct(subtree, seen_cb, &s));
	if (s.len > 0 && out) {
		memcpy(out, s.buf, s.len);
	}
	return s.len;
}

static void put(const char *subtree, const uint8_t *blob, size_t len)
{
	char key[24];

	key_of(key, sizeof(key), subtree);
	zassert_ok(settings_save_one(key, blob, len));
}

static void clean(void)
{
	char key[24];

	key_of(key, sizeof(key), LEGACY_SUBTREE);
	(void)settings_delete(key);
	key_of(key, sizeof(key), NEW_SUBTREE);
	(void)settings_delete(key);
}

static void *suite_setup(void)
{
	zassert_ok(mf_port_kv_init(&kv));
	return NULL;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	clean();
}

ZTEST_SUITE(kv_migrate, NULL, suite_setup, before, NULL, NULL);

ZTEST(kv_migrate, test_rules_under_the_old_key_are_read_and_moved_to_the_new_key_once)
{
	const uint8_t old_rules[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99};
	uint8_t got[64], again[64];
	uint8_t kept[64];

	put(LEGACY_SUBTREE, old_rules, sizeof(old_rules));
	zassert_equal(stored(NEW_SUBTREE, NULL), -ENOENT, "nothing under the new key yet");

	zassert_equal(kv.read(kv.ctx, got, sizeof(got)), sizeof(old_rules));
	zassert_mem_equal(got, old_rules, sizeof(old_rules));
	zassert_equal(stored(NEW_SUBTREE, kept), sizeof(old_rules), "the value is under the new key");
	zassert_mem_equal(kept, old_rules, sizeof(old_rules));
	zassert_equal(stored(LEGACY_SUBTREE, NULL), -ENOENT, "the old key is deleted");

	zassert_equal(kv.read(kv.ctx, again, sizeof(again)), sizeof(old_rules), "the second read comes from the new key");
	zassert_mem_equal(again, old_rules, sizeof(old_rules));
}

ZTEST(kv_migrate, test_the_new_key_wins_over_a_copy_left_under_the_old_key)
{
	const uint8_t old_rules[] = {1, 2, 3};
	const uint8_t new_rules[] = {9, 8, 7, 6};
	uint8_t got[64];

	put(LEGACY_SUBTREE, old_rules, sizeof(old_rules));
	put(NEW_SUBTREE, new_rules, sizeof(new_rules));
	zassert_equal(kv.read(kv.ctx, got, sizeof(got)), sizeof(new_rules));
	zassert_mem_equal(got, new_rules, sizeof(new_rules));
}

ZTEST(kv_migrate, test_nothing_stored_is_nothing_and_a_new_write_uses_the_new_key)
{
	const uint8_t rules[] = {5, 5, 5};
	uint8_t got[64];

	zassert_equal(kv.read(kv.ctx, got, sizeof(got)), -ENOENT);
	zassert_equal(kv.write(kv.ctx, rules, sizeof(rules)), 0);
	zassert_equal(stored(NEW_SUBTREE, NULL), sizeof(rules));
	zassert_equal(stored(LEGACY_SUBTREE, NULL), -ENOENT);
}

ZTEST(kv_migrate, test_a_factory_reset_removes_a_copy_that_was_never_moved)
{
	const uint8_t old_rules[] = {1, 2, 3};
	uint8_t got[64];

	put(LEGACY_SUBTREE, old_rules, sizeof(old_rules));
	zassert_equal(kv.erase(kv.ctx), 0);
	zassert_equal(kv.read(kv.ctx, got, sizeof(got)), -ENOENT, "the old rules do not come back");
}
