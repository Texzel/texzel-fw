#include "mf_gatt_perm.h"

#include "mf_gatt.h"

const mf_gatt_perm_t mf_gatt_perms[] = {
    {"relay", "command", MF_GATT_SLOT_COMMAND, MF_ATTR_WRITE, false, true, true},
    {"relay", "event", MF_GATT_SLOT_EVENT, MF_ATTR_NOTIFY, false, false, false},
    {"relay", "event ccc", MF_GATT_SLOT_EVENT, MF_ATTR_CCC, true, true, true},
    {"relay", "data", MF_GATT_SLOT_DATA, MF_ATTR_NOTIFY, false, false, false},
    {"relay", "data ccc", MF_GATT_SLOT_DATA, MF_ATTR_CCC, true, true, true},
    /* the diagnostics service exists only in a build that asks for it (off in a release build) and is held to the same rule */
    {"diag", "control", MF_GATT_SLOT_DIAG_CONTROL, MF_ATTR_WRITE, false, true, true},
    {"diag", "results", MF_GATT_SLOT_DIAG_RESULTS, MF_ATTR_NOTIFY, false, false, false},
    {"diag", "results ccc", MF_GATT_SLOT_DIAG_RESULTS, MF_ATTR_CCC, true, true, true},
    {"diag", "stream", MF_GATT_SLOT_DIAG_STREAM, MF_ATTR_NOTIFY, false, false, false},
    {"diag", "stream ccc", MF_GATT_SLOT_DIAG_STREAM, MF_ATTR_CCC, true, true, true},
};

const size_t mf_gatt_perms_count = sizeof(mf_gatt_perms) / sizeof(mf_gatt_perms[0]);

bool mf_gatt_perm_ok(const mf_gatt_perm_t *e)
{
    if (e->kind == MF_ATTR_NOTIFY) {
        return !e->readable && !e->writable;        /* the CCC is the gate */
    }
    if (e->kind == MF_ATTR_WRITE && !e->writable) {
        return false;
    }
    if (e->kind == MF_ATTR_CCC && !(e->readable && e->writable)) {
        return false;
    }
    return (e->readable || e->writable) && e->needs_auth;
}
