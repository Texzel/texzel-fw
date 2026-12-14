/*
 * Interface 8 (optional): the cryptography the recorder needs (docs/sec10-protocol.md).
 *
 * core/ never links a crypto library. A port fills this table (ports/zephyr/mf_crypto_psa.c uses PSA Crypto, which is CryptoCell on the
 * nRF52840 and nRF5340 and Oberon in software where it has none; the host tests use OpenSSL). Everything above these functions, which is
 * HKDF, HMAC, HPKE, the sealed segment format and the command check, is plain C in core/ and is the same on every board.
 *
 * Only NIST P-256 (secp256r1) and AES-128-GCM are asked for. Public keys are 65 byte uncompressed points (0x04 || X || Y). A private key
 * is never in core's memory: it stays behind a 32 bit handle that the backend owns. The long lived device key (the one in the KMU, or in
 * storage derived from the hardware unique key) is one such handle.
 */
#ifndef MF_CRYPTO_H
#define MF_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#define MF_P256_PUB 65u        /* uncompressed point */
#define MF_P256_DH 32u         /* the x coordinate of the shared point */
#define MF_ECDSA_SIG 64u       /* r || s, 32 bytes each, big endian */
#define MF_GCM_KEY 16u
#define MF_GCM_NONCE 12u
#define MF_GCM_TAG 16u

typedef uint32_t mf_key_t;     /* 0 is never a key */

typedef struct mf_crypto {
    void *ctx;
    /* Random bytes from the hardware generator. 0 or a negative errno. */
    int (*random)(void *ctx, uint8_t *out, size_t len);
    /* A fresh ephemeral P-256 key pair. The private half stays in the backend until key_destroy. */
    int (*key_generate)(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB]);
    void (*key_destroy)(void *ctx, mf_key_t key);
    /* ECDH. The peer point is checked to be on the curve; a bad point is -EINVAL. `out` is the x coordinate. */
    int (*ecdh)(void *ctx, mf_key_t key, const uint8_t peer[MF_P256_PUB], uint8_t out[MF_P256_DH]);
    /* The device identity key Kd. It is made on first use and kept in the key store of the board; the handle stays valid until reboot. */
    int (*device_key)(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB]);
    /* A new Kd (core/mf_sec.h, mf_sec_renew_device_key): the old one is destroyed in the key store and a fresh one made. Called when an enrolment starts, so that a key that
     * was stolen before stops being the key of this recorder. Optional: NULL keeps the old key. */
    int (*device_key_renew)(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB]);
    /* ECDSA over P-256 of a SHA-256 digest. 0 when the signature is good, -EBADMSG when it is not, -EINVAL for a bad key. */
    int (*ecdsa_verify)(void *ctx, const uint8_t pub[MF_P256_PUB], const uint8_t hash[32], const uint8_t sig[MF_ECDSA_SIG]);
    /* AES-128-GCM. `ct` has the length of `pt`; the tag is separate. gcm_open returns -EBADMSG for a tag that does not match. */
    int (*gcm_seal)(void *ctx, const uint8_t key[MF_GCM_KEY], const uint8_t nonce[MF_GCM_NONCE], const uint8_t *aad, size_t aad_len,
                    const uint8_t *pt, size_t len, uint8_t *ct, uint8_t tag[MF_GCM_TAG]);
    int (*gcm_open)(void *ctx, const uint8_t key[MF_GCM_KEY], const uint8_t nonce[MF_GCM_NONCE], const uint8_t *aad, size_t aad_len,
                    const uint8_t *ct, size_t len, const uint8_t tag[MF_GCM_TAG], uint8_t *pt);
} mf_crypto_t;

#endif /* MF_CRYPTO_H */
