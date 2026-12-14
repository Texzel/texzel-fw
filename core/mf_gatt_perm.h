/*
 * Who may touch which Bluetooth attribute.
 *
 * One table, kept next to the identifiers of core/mf_gatt.h. The Zephyr port builds its attributes from the macros in
 * ports/zephyr/mf_gatt_perm.h, which give every readable or writable attribute the same permission: an authenticated LE Secure
 * Connections link key (a bond made by numeric comparison). The host test (tests/test_gatt_perm.c) holds this table to the rule below,
 * and tools/check_gatt_perms.cmake holds the port's source files to the table (no other permission macro may appear in them).
 *
 * The rule:
 *   - an attribute that can be read or written needs an authenticated link, with no exception (command, the CCC of every notification);
 *   - an attribute that only notifies has no read or write access of its own: the CCC that switches it on is the gate;
 *   - nothing is open to an unpaired central: no command, no data, no wipe, no diagnostics.
 */
#ifndef MF_GATT_PERM_H
#define MF_GATT_PERM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    MF_ATTR_WRITE,                        /* a value the central writes */
    MF_ATTR_NOTIFY,                       /* a value the device only notifies */
    MF_ATTR_CCC,                          /* the client characteristic configuration of a notification */
} mf_attr_kind_t;

typedef struct {
    const char *service;                  /* "relay" or "diag" */
    const char *name;
    uint16_t slot;                        /* the slot of core/mf_gatt.h this attribute belongs to */
    mf_attr_kind_t kind;
    bool readable;                        /* the attribute answers a read */
    bool writable;                        /* the attribute takes a write */
    bool needs_auth;                      /* reads and writes need an authenticated, LE Secure Connections encrypted link */
} mf_gatt_perm_t;

extern const mf_gatt_perm_t mf_gatt_perms[];
extern const size_t mf_gatt_perms_count;

/* True when the entry follows the rule above. */
bool mf_gatt_perm_ok(const mf_gatt_perm_t *e);

#endif
