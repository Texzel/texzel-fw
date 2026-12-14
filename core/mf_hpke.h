/*
 * HMAC, HKDF and HPKE (RFC 9180). Plain C over mf_sha256 and the crypto interface (hal/mf_crypto.h).
 *
 * One suite only: DHKEM(P-256, HKDF-SHA256) (kem_id 0x0010), HKDF-SHA256 (0x0001), AES-128-GCM (0x0001), mode_auth (0x02). The recorder
 * is the sender, so it needs only the sealing side. The opening side is what the server and the app build; tests/support/sec10_open.c is
 * the reference in C and tools/sec10_ref.py the one in Python. Both are checked against RFC 9180 appendix A.3.3.
 */
#ifndef MF_HPKE_H
#define MF_HPKE_H

#include <stddef.h>
#include <stdint.h>

#include "mf_crypto.h"
#include "mf_sha256.h"

#define MF_HPKE_NK 16u         /* AES-128-GCM key */
#define MF_HPKE_NN 12u         /* AES-GCM nonce */
#define MF_HPKE_NSECRET 32u
#define MF_HPKE_TAG 16u

/* ---- HMAC-SHA256 and HKDF-SHA256 (RFC 2104, RFC 5869) */
typedef struct {
    mf_sha256_t inner;
    uint8_t opad[64];
} mf_hmac_t;

void mf_hmac_init(mf_hmac_t *h, const uint8_t *key, size_t key_len);
void mf_hmac_update(mf_hmac_t *h, const void *data, size_t len);
void mf_hmac_final(mf_hmac_t *h, uint8_t out[32]);
void mf_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32]);

void mf_hkdf_extract(const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len, uint8_t prk[32]);
/* `len` is at most 255 * 32. Returns 0, or -EINVAL for a longer output. */
int mf_hkdf_expand(const uint8_t prk[32], const uint8_t *info, size_t info_len, uint8_t *out, size_t len);

/* ---- the pieces of RFC 9180 the tests and the reference check one by one */

/* DHKEM AuthEncap or AuthDecap, after the two Diffie-Hellman outputs are known: shared_secret = ExtractAndExpand(dh1 || dh2, enc || pkR || pkS). */
int mf_hpke_kem_shared(const uint8_t dh1[MF_P256_DH], const uint8_t dh2[MF_P256_DH], const uint8_t enc[MF_P256_PUB], const uint8_t pk_r[MF_P256_PUB],
                       const uint8_t pk_s[MF_P256_PUB], uint8_t shared[MF_HPKE_NSECRET]);
/* KeySchedule for mode_auth with an empty psk. */
int mf_hpke_key_schedule(const uint8_t shared[MF_HPKE_NSECRET], const uint8_t *info, size_t info_len, uint8_t key[MF_HPKE_NK],
                         uint8_t base_nonce[MF_HPKE_NN]);

/*
 * SealAuth (RFC 9180 section 6.1, single shot): the recorder, whose static key is the device key `sk_s` with public half `pk_s`, seals `pt`
 * to the recipient `pk_r`. A fresh ephemeral key is made by the backend. `ct` receives pt_len + 16 bytes (the ciphertext and then the tag).
 * 0, or a negative errno from the backend.
 */
int mf_hpke_seal_auth(const mf_crypto_t *c, mf_key_t sk_s, const uint8_t pk_s[MF_P256_PUB], const uint8_t pk_r[MF_P256_PUB], const uint8_t *info,
                      size_t info_len, const uint8_t *aad, size_t aad_len, const uint8_t *pt, size_t pt_len, uint8_t enc[MF_P256_PUB], uint8_t *ct);

#endif
