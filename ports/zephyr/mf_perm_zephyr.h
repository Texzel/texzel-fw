/*
 * The permissions of every Texzel attribute (core/mf_gatt_perm.h is the table). Each readable or writable attribute needs an authenticated
 * key (security level 3 or 4, a bond made by numeric comparison) made with LE Secure Connections. Nothing in ports/zephyr may use another
 * BT_GATT_PERM_ macro for a readable or writable attribute: tools/check_gatt_perms.cmake fails the build checks when one does. A value that
 * only notifies has no permission of its own (BT_GATT_PERM_NONE) and is gated by its CCC.
 */
#ifndef MF_PERM_ZEPHYR_H
#define MF_PERM_ZEPHYR_H

#include <zephyr/bluetooth/gatt.h>

#define MF_PERM_WRITE (BT_GATT_PERM_WRITE_AUTHEN | BT_GATT_PERM_WRITE_LESC)
#define MF_PERM_READ (BT_GATT_PERM_READ_AUTHEN | BT_GATT_PERM_READ_LESC)
#define MF_PERM_NOTIFY_VALUE BT_GATT_PERM_NONE
#define MF_PERM_CCC (MF_PERM_READ | MF_PERM_WRITE)

#endif
