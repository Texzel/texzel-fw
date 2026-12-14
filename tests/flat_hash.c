/*
 * Host build of what the ESP32-S3 firmware does at start to report image_sha256 (ports/zephyr/mf_update_port.c): read the length tag, check it, hash the flash from offset
 * 0 for that many bytes. The "flash" here is a file. Used by tools/tests/test_image_tag.py, which compares the answer with Python's hash of the same bytes.
 *
 *   flat_hash <file> [flash_size]     prints the 64 hex digits, exit 0. Exit 1 when the tag is missing, unstamped or does not fit the flash (nothing is printed).
 *
 * The tag is found by its magic, because a host has no linker symbol; the firmware reads the object by name. Everything after that is the same core code.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mf_update.h"

static int file_read(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
    const struct { const uint8_t *p; size_t n; } *f = ctx;

    if (off > f->n || len > f->n - off) {
        return -1;
    }
    memcpy(buf, f->p + off, len);
    return 0;
}

int main(int argc, char **argv)
{
    static const uint8_t magic[8] = MF_IMAGE_TAG_MAGIC_INIT;
    FILE *fp;
    uint8_t *data;
    long n;
    uint32_t flash_size, length, inv;
    uint8_t digest[32];
    struct { const uint8_t *p; size_t n; } flash;

    if (argc < 2 || argc > 3 || (fp = fopen(argv[1], "rb")) == NULL) {
        fprintf(stderr, "usage: flat_hash <file> [flash_size]\n");
        return 2;
    }
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    data = malloc((size_t)n + 1);
    if (data == NULL || fread(data, 1, (size_t)n, fp) != (size_t)n) {
        return 2;
    }
    fclose(fp);
    flash_size = argc == 3 ? (uint32_t)strtoul(argv[2], NULL, 0) : (uint32_t)n;
    for (long at = 0; at + (long)sizeof(mf_image_tag_t) <= n; at++) {
        if (memcmp(data + at, magic, sizeof(magic)) != 0) {
            continue;
        }
        memcpy(&length, data + at + 8, 4);      /* little endian host, as the boards */
        memcpy(&inv, data + at + 12, 4);
        flash.p = data;
        flash.n = (size_t)n;
        if (!mf_image_tag_valid(length, inv, flash_size) || !mf_update_flat_sha256(file_read, &flash, length, digest)) {
            return 1;
        }
        for (int i = 0; i < 32; i++) {
            printf("%02x", digest[i]);
        }
        printf("\n");
        return 0;
    }
    return 1;
}
