/* Texzel additions to MCUboot's simulator (tools/bootsim/setup copies this into the simulator's csupport/).
 *
 * The simulator's own C entry point is invoke_boot_go (run.c). The application side of MCUboot, what Zephyr's image management group calls
 * after "image test", "image confirm" and at boot, is boot_set_pending_multi, boot_set_confirmed_multi and boot_swap_type_multi in
 * bootutil_public.c. These wrappers call exactly those functions on the simulated flash, the same way invoke_boot_go sets the flash up,
 * so that a test can mark an image the way the firmware does and read the trailer back with MCUboot's own reader. Nothing here decides
 * anything about an image. */

#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <bootutil/bootutil.h>
#include <bootutil/bootutil_public.h>
#include <flash_map_backend/flash_map_backend.h>
#include <sysflash/sysflash.h>

#include "bootsim.h"

struct area_desc;
struct sim_context;
extern void sim_set_flash_areas(struct area_desc *areas);
extern void sim_reset_flash_areas(void);
extern void sim_set_context(struct sim_context *ctx);
extern void sim_reset_context(void);

/* A power cut in the middle of a write. The simulator's counter stops a boot before the nth flash operation, so a write is either
 * whole or missing. A real flash programs a 16 byte magic in units of its write size, and a cut between two units leaves it half written: the
 * magic then reads as BOOT_MAGIC_BAD. With the torn mode on, the write the counter stops is half done (its first units, never the last) before the
 * boot is abandoned. setup patches flash_area_write in run.c to call mf_torn_write. */
extern int sim_flash_write(uint8_t dev_id, uint32_t offset, const uint8_t *src, uint32_t size);
extern uint32_t sim_flash_align(uint8_t id);

static int mf_torn;

void mf_set_torn(int on)
{
    mf_torn = on;
}

void mf_torn_write(uint8_t dev, uint32_t off, const void *src, uint32_t len)
{
    uint32_t align, half;

    if (!mf_torn) {
        return;
    }
    align = sim_flash_align(dev);
    half = (len / 2) / align * align;
    /* MF_BOOTSIM_TORN_BYTES=N: the write is cut after N bytes instead of half (a cut inside the first words of a 1024 byte copy chunk, docs/stock-bootloaders.md) */
    if (getenv("MF_BOOTSIM_TORN_BYTES") != NULL) {
        uint32_t n = (uint32_t)atoi(getenv("MF_BOOTSIM_TORN_BYTES"));
        half = (n < len ? n : len - align) / align * align;
    }
    if (half > 0) {
        (void)sim_flash_write(dev, off, (const uint8_t *)src, half);
    }
}

int mf_set_pending(struct sim_context *ctx, struct area_desc *adesc, int image_index, int permanent)
{
    int rc;

    sim_set_flash_areas(adesc);
    sim_set_context(ctx);
    rc = boot_set_pending_multi(image_index, permanent);
    sim_reset_flash_areas();
    sim_reset_context();
    return rc;
}

int mf_set_confirmed(struct sim_context *ctx, struct area_desc *adesc, int image_index)
{
    int rc;

    sim_set_flash_areas(adesc);
    sim_set_context(ctx);
    rc = boot_set_confirmed_multi(image_index);
    sim_reset_flash_areas();
    sim_reset_context();
    return rc;
}

/* What the next boot would do for this image: one of the BOOT_SWAP_TYPE_ values (NONE 1, TEST 2, PERM 3, REVERT 4, FAIL 5). */
int mf_swap_type(struct sim_context *ctx, struct area_desc *adesc, int image_index)
{
    int rc;

    sim_set_flash_areas(adesc);
    sim_set_context(ctx);
    rc = boot_swap_type_multi(image_index);
    sim_reset_flash_areas();
    sim_reset_context();
    return rc;
}

/* Where MCUboot keeps the swap size of an interrupted swap, as an offset in the slot (mcuboot PR 2997 and 3013: the test overwrites it
 * with a value no swap could have stored). The layout is boot_swap_size_off() of bootutil_misc.h (swap using move and swap using scratch; the
 * swap using offset layout has one more field in front: the swapoffset build of tools/bootsim/build). secondary is 0 for the primary slot, 1 for the second, 2 for the scratch
 * area (swap using scratch keeps the size there while the swap runs). Returns 0 when the slot cannot be opened. */
uint32_t mf_swap_size_off(struct sim_context *ctx, struct area_desc *adesc, int image_index, int secondary)
{
    const struct flash_area *fap;
    int id = secondary == 2 ? FLASH_AREA_IMAGE_SCRATCH
           : secondary ? FLASH_AREA_IMAGE_SECONDARY(image_index) : FLASH_AREA_IMAGE_PRIMARY(image_index);
    uint32_t off = 0;

    sim_set_flash_areas(adesc);
    sim_set_context(ctx);
    if (flash_area_open(id, &fap) == 0) {
        off = boot_swap_info_off(fap) - BOOT_MAX_ALIGN;
#if defined(MCUBOOT_SWAP_USING_OFFSET)
        off -= BOOT_MAX_ALIGN;      /* the unprotected TLV sizes sit between the swap size and the swap info */
#endif
        flash_area_close(fap);
    }
    sim_reset_flash_areas();
    sim_reset_context();
    return off;
}

/* The trailer of one slot as MCUboot reads it. out = {magic, swap_type, copy_done, image_ok}; magic is BOOT_MAGIC_GOOD 1, BAD 2, UNSET 3,
 * ANY 4, NOTGOOD 5; the flags are BOOT_FLAG_SET 1, BAD 2, UNSET 3, ANY 4. */
int mf_slot_state(struct sim_context *ctx, struct area_desc *adesc, int image_index, int secondary, uint8_t out[4])
{
    struct boot_swap_state st;
    int id = secondary ? FLASH_AREA_IMAGE_SECONDARY(image_index) : FLASH_AREA_IMAGE_PRIMARY(image_index);
    int rc;

    memset(&st, 0, sizeof(st));
    sim_set_flash_areas(adesc);
    sim_set_context(ctx);
    rc = boot_read_swap_state_by_id(id, &st);
    sim_reset_flash_areas();
    sim_reset_context();
    out[0] = st.magic;
    out[1] = st.swap_type;
    out[2] = st.copy_done;
    out[3] = st.image_ok;
    return rc;
}
