/*
 * The host's crypto backend for the sealed audio tests (OpenSSL), and the server side reference in C. It fills hal/mf_crypto.h, and it can be
 * scripted: a test hands it the random bytes and the ephemeral private keys the recorder is to draw, so a sealed segment is the same bytes
 * every run and equals the vectors in docs/sec10-protocol.md.
 */
#ifndef TB_CRYPTO_H
#define TB_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mf_crypto.h"

#define TB_KEYS 64

typedef struct tb {
    void *keys[TB_KEYS];            /* EC_KEY handles; mf_key_t is the index plus one */
    uint8_t rnd[512];               /* scripted random bytes, used first */
    size_t rnd_len, rnd_pos;
    uint8_t eph[8][32];             /* scripted ephemeral private keys, used first */
    int eph_n, eph_pos;
    bool have_dev;
    mf_key_t dev;
    uint8_t dev_sk[32];
    unsigned long long calls_ecdh, calls_gen, calls_gcm, calls_verify, renews;
    mf_crypto_t cr;
} tb_t;

void tb_init(tb_t *t);
void tb_free(tb_t *t);
const mf_crypto_t *tb_crypto(tb_t *t);

void tb_script_random(tb_t *t, const uint8_t *bytes, size_t n);
void tb_script_ephemeral(tb_t *t, const uint8_t sk[32]);
/* The device key the recorder will report. */
void tb_set_device_key(tb_t *t, const uint8_t sk[32]);

/* A key from its private scalar. */
int tb_import(tb_t *t, const uint8_t sk[32], mf_key_t *key, uint8_t pub[MF_P256_PUB]);
int tb_new_pair(uint8_t sk[32], uint8_t pub[MF_P256_PUB]);
int tb_sign(const uint8_t sk[32], const uint8_t hash[32], uint8_t sig[MF_ECDSA_SIG]);

/* Hex text to bytes (whitespace skipped); returns the byte count. */
size_t tb_hex(const char *hex, uint8_t *out, size_t cap);
void tb_tohex(const uint8_t *in, size_t n, char *out);

/* ---- what the server and the app do with a sealed segment (the reference the real ones are checked against) */

/* Open the wrap of one role ('S' server, 'V' phone) in a segment header with the recipient's private key. `kmac` is filled for 'S' only. */
int s10_open_header(tb_t *t, char role, const uint8_t recipient_sk[32], const uint8_t recipient_pub[MF_P256_PUB], const uint8_t dev_pub[MF_P256_PUB],
                    const uint8_t *hdr, size_t hdr_len, uint8_t kseg[16], uint8_t kmac[32]);

typedef struct {
    uint32_t idx;
    bool last;
    uint8_t npk;
    uint8_t pt[1024];
    size_t pt_len;
} s10_block_t;

/* Open one block record (the store's 4 byte record header already removed). `kmac` NULL checks the GCM tag only (the phone); otherwise the MAC too (the server). */
int s10_open_block(tb_t *t, const uint8_t *ids, size_t ids_len, const uint8_t kseg[16], const uint8_t *kmac, const uint8_t *rec, size_t rec_len,
                   s10_block_t *out);

#endif
