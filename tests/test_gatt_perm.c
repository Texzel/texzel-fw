/* the permission table of the Bluetooth attributes (core/mf_gatt_perm.h). Nothing readable or writable is open to a central that has
 * no authenticated key, a value that only notifies has no access of its own, and the table names every slot of core/mf_gatt.h. The port's source
 * files are held to the table by tools/check_gatt_perms.cmake (run by ctest as gatt_perm_source). */
#include <string.h>

#include "mf_gatt.h"
#include "mf_gatt_perm.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_every_entry_of_the_table_follows_the_rule(void)
{
    TEST_ASSERT_GREATER_THAN_UINT(0, mf_gatt_perms_count);
    for (size_t i = 0; i < mf_gatt_perms_count; i++) {
        TEST_ASSERT_TRUE_MESSAGE(mf_gatt_perm_ok(&mf_gatt_perms[i]), mf_gatt_perms[i].name);
    }
}

static void test_no_attribute_can_be_read_or_written_without_an_authenticated_key(void)
{
    for (size_t i = 0; i < mf_gatt_perms_count; i++) {
        const mf_gatt_perm_t *e = &mf_gatt_perms[i];

        if (e->readable || e->writable) {
            TEST_ASSERT_TRUE_MESSAGE(e->needs_auth, e->name);
        }
    }
}

static void test_a_value_that_only_notifies_has_no_read_or_write_access(void)
{
    for (size_t i = 0; i < mf_gatt_perms_count; i++) {
        const mf_gatt_perm_t *e = &mf_gatt_perms[i];

        if (e->kind == MF_ATTR_NOTIFY) {
            TEST_ASSERT_FALSE_MESSAGE(e->readable || e->writable, e->name);
        }
    }
}

static void test_every_notification_has_a_ccc_with_the_same_gate(void)
{
    for (size_t i = 0; i < mf_gatt_perms_count; i++) {
        const mf_gatt_perm_t *n = &mf_gatt_perms[i];
        bool found = false;

        if (n->kind != MF_ATTR_NOTIFY) {
            continue;
        }
        for (size_t j = 0; j < mf_gatt_perms_count; j++) {
            const mf_gatt_perm_t *c = &mf_gatt_perms[j];

            if (c->kind == MF_ATTR_CCC && c->slot == n->slot && strcmp(c->service, n->service) == 0) {
                found = c->needs_auth && c->readable && c->writable;
            }
        }
        TEST_ASSERT_TRUE_MESSAGE(found, n->name);
    }
}

static void test_the_table_covers_every_slot_of_both_services(void)
{
    static const uint16_t relay[] = {MF_GATT_SLOT_COMMAND, MF_GATT_SLOT_EVENT, MF_GATT_SLOT_DATA};
    static const uint16_t diag[] = {MF_GATT_SLOT_DIAG_CONTROL, MF_GATT_SLOT_DIAG_RESULTS, MF_GATT_SLOT_DIAG_STREAM};

    for (size_t k = 0; k < 3; k++) {
        bool in_relay = false, in_diag = false;

        for (size_t i = 0; i < mf_gatt_perms_count; i++) {
            in_relay = in_relay || (strcmp(mf_gatt_perms[i].service, "relay") == 0 && mf_gatt_perms[i].slot == relay[k]);
            in_diag = in_diag || (strcmp(mf_gatt_perms[i].service, "diag") == 0 && mf_gatt_perms[i].slot == diag[k]);
        }
        TEST_ASSERT_TRUE(in_relay);
        TEST_ASSERT_TRUE(in_diag);
    }
}

static void test_the_rule_rejects_an_open_command_and_an_open_ccc(void)
{
    mf_gatt_perm_t open_cmd = {"relay", "command", MF_GATT_SLOT_COMMAND, MF_ATTR_WRITE, false, true, false};
    mf_gatt_perm_t open_ccc = {"relay", "event ccc", MF_GATT_SLOT_EVENT, MF_ATTR_CCC, true, true, false};
    mf_gatt_perm_t readable_value = {"relay", "event", MF_GATT_SLOT_EVENT, MF_ATTR_NOTIFY, true, false, true};
    mf_gatt_perm_t half_ccc = {"relay", "event ccc", MF_GATT_SLOT_EVENT, MF_ATTR_CCC, true, false, true};

    TEST_ASSERT_FALSE(mf_gatt_perm_ok(&open_cmd));
    TEST_ASSERT_FALSE(mf_gatt_perm_ok(&open_ccc));
    TEST_ASSERT_FALSE(mf_gatt_perm_ok(&readable_value));
    TEST_ASSERT_FALSE(mf_gatt_perm_ok(&half_ccc));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_entry_of_the_table_follows_the_rule);
    RUN_TEST(test_no_attribute_can_be_read_or_written_without_an_authenticated_key);
    RUN_TEST(test_a_value_that_only_notifies_has_no_read_or_write_access);
    RUN_TEST(test_every_notification_has_a_ccc_with_the_same_gate);
    RUN_TEST(test_the_table_covers_every_slot_of_both_services);
    RUN_TEST(test_the_rule_rejects_an_open_command_and_an_open_ccc);
    return UNITY_END();
}
