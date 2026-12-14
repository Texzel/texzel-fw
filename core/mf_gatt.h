/*
 * The Bluetooth identifiers of the Texzel relay service, final. The server owns the list (texzel_server/protocol/gatt.py and
 * the fixture gatt_uuids.tsv); this header is its twin, and a host test compares the two.
 *
 * One 128 bit base, every Texzel service and characteristic is the base with a 16 bit slot written into the second half of its first
 * group:
 *
 *     7a1f SSSS - 6d72 - 4969 - 9c3e - 5b2d8f4a1c07        SSSS is the slot
 *
 * The base is random (a version 4 UUID with the slot field zeroed), owned by texzel, and not shared with the Omi storage service of the
 * current firmware (30295780-...): an old app that finds the Omi UUIDs writes binary commands, and this firmware speaks JSON.
 * Slots: 0001 to 00ff are for the relay service on a wearable, 0100 to 01ff are kept for a second service (the tray's, if it ever
 * advertises one), 0200 to 02ff are the diagnostics service (docs/diagnostics.md; the relay's table does not list it, because the
 * relay never speaks it, a tester's page does). Nothing else may use the base.
 *
 * The firmware update service is not ours: mcumgr's SMP service (8d53dc1d-1db7-4cd3-868b-8a527460aa84) and its characteristic
 * (da2e7828-fbce-4e01-ae9e-261174997c48) are the standard ones, and the tools that update a board (nRF Connect, the app, the tray)
 * look for exactly those.
 */
#ifndef MF_GATT_H
#define MF_GATT_H

#define MF_GATT_SLOT_SERVICE 0x0001u    /* primary service, in the advertising data; the name of the wearable is in the scan response */
#define MF_GATT_SLOT_COMMAND 0x0002u    /* write, write without response: the relay's commands (JSON, protocol.models.Command) */
#define MF_GATT_SLOT_EVENT 0x0003u      /* notify: capability, status, segment records, notes and replies (JSON), split in chunks of one flag byte */
#define MF_GATT_SLOT_DATA 0x0004u       /* notify: the chunk frames of a segment read (core/mf_xfer.h), one frame per notification */

/* The diagnostics service (the benchmark image, and the logging mode of the main image). Text lines, see docs/diagnostics.md. */
#define MF_GATT_SLOT_DIAG_SERVICE 0x0201u
#define MF_GATT_SLOT_DIAG_CONTROL 0x0202u   /* write, write without response: T <epoch_ms>, C <connect_ms> <bytes> <ms>, R, G, and in logging mode L0 L1 K0 K1 X */
#define MF_GATT_SLOT_DIAG_RESULTS 0x0203u   /* notify: the dump text in pieces of MTU minus 3 */
#define MF_GATT_SLOT_DIAG_STREAM 0x0204u    /* notify: filler for the throughput test */

/* The five fields of a 128 bit UUID, in the order of Zephyr's BT_UUID_128_ENCODE (w32, w1, w2, w3, w48). */
#define MF_GATT_UUID_FIELDS(slot) (0x7a1f0000u | (slot)), 0x6d72, 0x4969, 0x9c3e, 0x5b2d8f4a1c07ull

#endif /* MF_GATT_H */
