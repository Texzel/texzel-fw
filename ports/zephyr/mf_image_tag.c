/*
 * The length tag of the ESP32-S3 images (core/mf_update.h, docs/ota-ble.md "The hash of the running image").
 *
 * The file zephyr.bin of these boards has no header that says where it ends. This object sits in the read only data of the application. It is built unstamped (all ones),
 * and tools/stamp_image_length.py, run by drivers/CMakeLists.txt after the last step that writes zephyr.bin, writes the size of the file into it. Nothing in the
 * firmware compares the magic: the file must hold it once, because the build step finds the tag by it.
 */
#include <zephyr/kernel.h>

#include "mf_update.h"

#ifdef CONFIG_SOC_SERIES_ESP32S3
/* const, not volatile: a const volatile object lands in .data, which is a RAM segment of the image that esptool has checksummed. The readers use volatile reads. */
const mf_image_tag_t mf_image_tag __used = {
	.magic = MF_IMAGE_TAG_MAGIC_INIT,
	.length = 0xFFFFFFFFu,
	.length_inv = 0xFFFFFFFFu,
};
#endif
