#ifndef MF_SHA256_H
#define MF_SHA256_H

#include <stddef.h>
#include <stdint.h>

/* SHA 256, for the hash of each segment (the server checks it). Streaming, no allocation. */
typedef struct {
    uint32_t h[8];
    uint8_t buf[64];
    uint64_t total;
    uint32_t fill;
} mf_sha256_t;

void mf_sha256_init(mf_sha256_t *s);
void mf_sha256_update(mf_sha256_t *s, const void *data, size_t len);
void mf_sha256_final(mf_sha256_t *s, uint8_t out[32]);
void mf_sha256_hex(const uint8_t digest[32], char out[65]);

#endif
