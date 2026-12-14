/*
 * The update record of the application (core/mf_floor.h, docs/ota-ble.md): a small blob in the settings that holds the version floor.
 * There is no trial boot and no confirm step: the bootloaders that the boards ship with swap nothing and revert nothing.
 */
#include <string.h>

#include "mf_zephyr.h"

void mf_port_boot_init(mf_boot_io_t *b)
{
	memset(b, 0, sizeof(*b));
#ifdef CONFIG_MF_SETTINGS
	if (mf_port_bootkv_init(&b->kv) != 0) {
		memset(&b->kv, 0, sizeof(b->kv));              /* no record: the floor is the minimum version until one is stored */
	}
#endif
}
