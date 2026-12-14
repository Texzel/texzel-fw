#ifndef MF_CRC32_H
#define MF_CRC32_H

#include <stddef.h>
#include <stdint.h>

/* CRC 32 IEEE (the same polynomial as Zephyr's crc32_ieee, so a ring written by either reads back in the other). */
uint32_t mf_crc32(uint32_t seed, const void *data, size_t len);

#endif
