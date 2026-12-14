/*
 * The Bluetooth update door and the in app update gate (docs/ota-ble.md). The decisions are in core/mf_update.h and app/src/mf_app.c; this file only does what the
 * board must do.
 *
 *   ble  The SMP service (image upload and restart) is not in the GATT table at boot. The window shows it. It needs an authenticated, encrypted bond
 *        (CONFIG_MCUMGR_TRANSPORT_BT_PERM_RW_AUTHEN) and, while this flag is down, every request that still arrives is refused by a hook.
 *
 * The bootloader of the board (Omi's MCUboot on the CV1, Seeed's on the Clip) checks no key of ours, so these hooks are the gate:
 *   upload   the first chunk is checked for a header and for the version floor before one byte is written.
 *   state    `image test` and `image confirm` start the copy. They are refused unless the cable is in, the cell is high enough, and the second slot holds exactly the
 *            image that the signed update_mode command approved (its SHA-256).
 */
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>

#include "mf_floor.h"
#include "mf_update.h"
#include "mf_zephyr.h"

#ifdef CONFIG_MF_UPDATE_BLE
#include <soc.h>
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt_callbacks.h>
#include <zephyr/mgmt/mcumgr/transport/smp_bt.h>
#include <zephyr/storage/flash_map.h>

static atomic_t window;
static bool shown;

static bool usb_present(void *ctx)
{
	ARG_UNUSED(ctx);
#if defined(CONFIG_SOC_SERIES_NRF52)
	return (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
#elif defined(CONFIG_SOC_SERIES_NRF53)
	return (NRF_USBREGULATOR_S->USBREGSTATUS & USBREG_USBREGSTATUS_VBUSDETECT_Msk) != 0;
#else
#error "no VBUS check for this SoC"
#endif
}

/* The ids of the SMP commands (image group: state is 0; OS group: reset is 5). */
#define MF_IMG_MGMT_ID_STATE 0
#define MF_OS_MGMT_ID_RESET 5

/* The approval of the signed command: the hash of the image, set by the application, read by the SMP thread. */
static uint8_t approved_sha[32];
static bool approved;
static struct k_spinlock gate_lock;

static void set_approved(void *ctx, const uint8_t *sha)
{
	k_spinlock_key_t key;

	ARG_UNUSED(ctx);
	key = k_spin_lock(&gate_lock);
	approved = sha != NULL;
	if (sha != NULL) {
		memcpy(approved_sha, sha, sizeof(approved_sha));
	}
	k_spin_unlock(&gate_lock, key);
}

/* The version floor (core/mf_update.h): set by the application at start and each time it rises, read by the SMP thread. */
static char floor_ver[MF_VERSION_MAX] = CONFIG_MF_UPDATE_MIN_VERSION;

static void set_floor(void *ctx, const char *floor)
{
	k_spinlock_key_t key;

	ARG_UNUSED(ctx);
	key = k_spin_lock(&gate_lock);
	strncpy(floor_ver, floor, sizeof(floor_ver) - 1);
	floor_ver[sizeof(floor_ver) - 1] = '\0';
	k_spin_unlock(&gate_lock, key);
}

#ifdef CONFIG_MF_UPDATE_COPY_GUARD
/* The application's latest verdict on the cell (core/mf_update.h, MF_UPDATE_COPY_MIN_BATTERY_PCT). The cable is read here, at the moment of the command. */
static atomic_t battery_fine;

static void copy_allowed(void *ctx, bool ok)
{
	ARG_UNUSED(ctx);
	atomic_set(&battery_fine, ok ? 1 : 0);
}
#endif

/* The second slot of the application image, read through the flash map. */
static int slot_read(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
	const struct flash_area *fa = ctx;

	return flash_area_read(fa, off, buf, len);
}

/* The hash gate: the second slot against the approved hash, the header and the floor. */
static mf_update_refusal_t slot_gate(void)
{
	const struct flash_area *fa;
	char floor[MF_VERSION_MAX];
	uint8_t sha[32];
	bool have;
	k_spinlock_key_t key;
	mf_update_refusal_t why;

	key = k_spin_lock(&gate_lock);
	have = approved;
	memcpy(sha, approved_sha, sizeof(sha));
	memcpy(floor, floor_ver, sizeof(floor));
	k_spin_unlock(&gate_lock, key);
	if (!have) {
		return MF_UPDATE_E_NO_HASH;
	}
	if (flash_area_open(FIXED_PARTITION_ID(slot1_partition), &fa) != 0) {
		return MF_UPDATE_E_BAD_IMAGE;
	}
	why = mf_update_slot_check(slot_read, (void *)fa, (uint32_t)fa->fa_size, sha, CONFIG_MF_FW_VERSION, floor, CONFIG_MF_UPDATE_MIN_VERSION);
	flash_area_close(fa);
	return why;
}

/* The first chunk of an upload (offset 0) holds the image header. An image below the minimum, the floor or the running version, or a first chunk that is not a header, is
 * refused here with its own SMP code, before one byte goes to the second slot. The hash gate at `image test` is the lock. */
static enum mgmt_cb_return upload_check(uint32_t event, enum mgmt_cb_return prev_status, int32_t *rc, uint16_t *group, bool *abort_more, void *data, size_t data_size)
{
	const struct img_mgmt_upload_check *chk = data;
	char floor[MF_VERSION_MAX];
	k_spinlock_key_t key;
	mf_update_refusal_t why;

	ARG_UNUSED(event);
	ARG_UNUSED(prev_status);
	ARG_UNUSED(group);
	if (chk == NULL || data_size < sizeof(*chk) || chk->req == NULL) {
		*rc = MGMT_ERR_EINVAL;
		*abort_more = true;
		return MGMT_CB_ERROR_RC;
	}
	if (chk->req->off != 0) {
		return MGMT_CB_OK;                                    /* a later chunk of an upload whose first chunk was checked */
	}
	key = k_spin_lock(&gate_lock);
	memcpy(floor, floor_ver, sizeof(floor));
	k_spin_unlock(&gate_lock, key);
	why = mf_update_image_check(chk->req->img_data.value, chk->req->img_data.len, CONFIG_MF_FW_VERSION, floor, CONFIG_MF_UPDATE_MIN_VERSION);
	if (why != MF_UPDATE_OK) {
		*rc = mf_update_copy_rc(why);
		*abort_more = true;
		return MGMT_CB_ERROR_RC;
	}
	return MGMT_CB_OK;
}

static struct mgmt_callback upload_cb = {.callback = upload_check, .event_id = MGMT_EVT_OP_IMG_MGMT_DFU_CHUNK};

/* Every SMP request outside the window is refused, in case the service is still known to a peer (an open connection that discovered it earlier). Inside the window, the
 * commands that start the copy go through the copy guard and the hash gate. Uploading an image to the second slot starts nothing, so it is not held back here. */
static enum mgmt_cb_return gate(uint32_t event, enum mgmt_cb_return prev_status, int32_t *rc, uint16_t *group, bool *abort_more, void *data, size_t data_size)
{
	const struct mgmt_evt_op_cmd_arg *arg = data;

	ARG_UNUSED(event);
	ARG_UNUSED(prev_status);
	ARG_UNUSED(group);
	if (atomic_get(&window) == 0) {
		*rc = MGMT_ERR_EACCESSDENIED;
		*abort_more = true;
		return MGMT_CB_ERROR_RC;
	}
	if (arg != NULL && data_size >= sizeof(*arg) && arg->op == MGMT_OP_WRITE) {
		bool state = arg->group == MGMT_GROUP_ID_IMAGE && arg->id == MF_IMG_MGMT_ID_STATE;
		bool reset = arg->group == MGMT_GROUP_ID_OS && arg->id == MF_OS_MGMT_ID_RESET;

#ifdef CONFIG_MF_UPDATE_COPY_GUARD
		if (state || reset) {
			mf_update_refusal_t why = mf_update_copy_check(usb_present(NULL), atomic_get(&battery_fine) != 0 ? 100 : 0);

			if (why != MF_UPDATE_OK) {
				*rc = mf_update_copy_rc(why);          /* "Plug in the cable to update", or the cell is low */
				*abort_more = true;
				return MGMT_CB_ERROR_RC;
			}
		}
#endif
		if (state) {
			mf_update_refusal_t why = slot_gate();

			if (why != MF_UPDATE_OK) {
				*rc = mf_update_copy_rc(why);          /* not the image that the server approved: nothing is marked, so nothing is copied */
				*abort_more = true;
				return MGMT_CB_ERROR_RC;
			}
		}
	}
	return MGMT_CB_OK;
}

static struct mgmt_callback gate_cb = {.callback = gate, .event_id = MGMT_EVT_OP_CMD_RECV};

#ifdef CONFIG_MF_UPDATE_USB
#include <zephyr/drivers/uart.h>

/* The receiver of the CDC ACM port that carries the SMP serial transport. Off means the transport never sees a byte. */
static void usb_rx(bool on)
{
	const struct device *dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_uart_mcumgr));

	if (!device_is_ready(dev)) {
		return;
	}
	if (on) {
		uart_irq_rx_enable(dev);
	} else {
		uart_irq_rx_disable(dev);
	}
}
#else
#define usb_rx(on) ((void)(on))
#endif

static void ble_window(void *ctx, bool open)
{
	ARG_UNUSED(ctx);
	atomic_set(&window, open ? 1 : 0);
	usb_rx(false);                                        /* a Bluetooth window, or none, never takes a request on the cable */
	if (open && !shown) {
		shown = smp_bt_register() == 0;
	} else if (!open && shown) {
		if (smp_bt_unregister() == 0) {
			shown = false;
		}
	}
}

#ifdef CONFIG_MF_UPDATE_USB
/* The window is bound to the door that the signed command named. The hook above cannot see which transport a request came from, so each door is closed at its own
 * transport: the Bluetooth service is out of the GATT table outside a Bluetooth window (ble_window), and the receiver of the CDC port is off outside a cable window
 * (usb_rx), so a Bluetooth window never takes a request on the cable. The port still enumerates when the cable is in. */
static void usb_window(void *ctx, bool open)
{
	ARG_UNUSED(ctx);
	atomic_set(&window, open ? 1 : 0);
	usb_rx(open);
}
#endif
#endif /* CONFIG_MF_UPDATE_BLE */

#ifdef CONFIG_MF_UPDATE_BLE
/* The hash of the image that runs, worked out once at start from the active slot (one pass over the image, about the size of the image in reads). */
static uint8_t running_sha[32];

static const uint8_t *running_hash(void)
{
	const struct flash_area *fa;
	bool ok;

	if (flash_area_open(FIXED_PARTITION_ID(slot0_partition), &fa) != 0) {
		return NULL;
	}
	ok = mf_update_image_sha256(slot_read, (void *)fa, (uint32_t)fa->fa_size, running_sha);
	flash_area_close(fa);
	return ok ? running_sha : NULL;
}
#elif defined(CONFIG_SOC_SERIES_NRF52)
/* The DK1 and DK2 stay behind Seeed's UF2 bootloader: no MCUboot header, one application image at __rom_region_start. The image is the content of zephyr.bin, and its
 * length is the linker's _flash_used. The flash of the nRF52 is mapped into the address space, so the hash reads it in place. This is the route that a UF2 drag changes,
 * and a server compares this value with the SHA-256 of the zephyr.bin it approved. */
#include "mf_sha256.h"

extern const char __rom_region_start[];
extern const char _flash_used[];

static uint8_t running_sha[32];

static const uint8_t *running_hash(void)
{
	mf_sha256_t sha;

	mf_sha256_init(&sha);
	mf_sha256_update(&sha, (const uint8_t *)__rom_region_start, (size_t)(uintptr_t)_flash_used);
	mf_sha256_final(&sha, running_sha);
	return running_sha;
}
#elif defined(CONFIG_SOC_SERIES_ESP32S3)
/* The ESP32-S3 boards: zephyr.bin is one flat file from flash offset 0 (the 2nd stage bootloader, padding, the application at the partition). The build step
 * (tools/stamp_image_length.py) wrote the size of that file into the tag (ports/zephyr/mf_image_tag.c), so the hash covers the flash from offset 0 for that many bytes,
 * the same bytes the server hashes. A build that was not stamped has no hash: the field stays out of the capability record. */
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/devicetree.h>

extern const mf_image_tag_t mf_image_tag;

static uint8_t running_sha[32];

static int esp_flash_rd(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
	return flash_read((const struct device *)ctx, off, buf, len);
}

static const uint8_t *running_hash(void)
{
	const struct device *fl = DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
	uint32_t length = *(const volatile uint32_t *)&mf_image_tag.length;   /* a volatile read: the ELF holds all ones, and the build step changes the file */

	if (!device_is_ready(fl) || !mf_image_tag_valid(length, *(const volatile uint32_t *)&mf_image_tag.length_inv, DT_REG_SIZE(DT_CHOSEN(zephyr_flash)))) {
		return NULL;
	}
	return mf_update_flat_sha256(esp_flash_rd, (void *)fl, length, running_sha) ? running_sha : NULL;
}
#else
static const uint8_t *running_hash(void)
{
	return NULL;
}
#endif

void mf_port_update_init(mf_update_io_t *u)
{
	memset(u, 0, sizeof(*u));
	u->running_sha256 = running_hash();
#ifdef CONFIG_MF_UPDATE_BLE
	mgmt_callback_register(&gate_cb);
	mgmt_callback_register(&upload_cb);
	u->set_floor = set_floor;
	u->set_approved = set_approved;
	shown = true;                                        /* the transport registers the service itself at start */
	ble_window(NULL, false);                              /* hidden is the state at boot */
	u->ble_supported = true;
	u->ble_window = ble_window;
	u->usb_present = usb_present;                        /* the guard looks at the cable */
#ifdef CONFIG_MF_UPDATE_USB
	u->usb_supported = true;
	u->usb_window = usb_window;
#endif
#ifdef CONFIG_MF_UPDATE_COPY_GUARD
	u->copy_guard = true;
	u->copy_allowed = copy_allowed;
#endif
#endif
}
