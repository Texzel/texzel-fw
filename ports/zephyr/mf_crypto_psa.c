/*
 * Interface 8 on a Zephyr image: hal/mf_crypto.h over PSA Crypto.
 *
 *   nRF52840 and nRF5340   nRF Security with the CryptoCell driver (CryptoCell 310 and 312 do P-256, SHA-256 and the random generator; AES-GCM
 *                          is done by Oberon where the CryptoCell has no GCM, see docs/sec10-protocol.md section 9). The device key is a persistent
 *                          key in the internal trusted storage, whose encryption key comes from the hardware unique key (HUK library) on the nRF5340
 *                          (the KMU, written by the application at its first start). The nRF52840 has no such key and its stock UF2 bootloader cannot
 *                          load one, so its storage key is a hash of the chip's device id (weak, docs/firmware-modes.md).
 *   native_sim             mbedTLS's PSA implementation in software, the same API. The simulated recorder keeps its device key in the same storage
 *                          (a file of the simulator's flash), so a reboot of a test keeps the identity.
 *
 * Everything above this file is plain C that does not know which of these it runs on.
 */
#include <errno.h>
#include <string.h>

#include <psa/crypto.h>
#include <zephyr/logging/log.h>

#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_crypto, LOG_LEVEL_INF);

/* The persistent key of the recorder's identity. A fixed id in the application range of PSA key ids. */
#define MF_DEVICE_KEY_ID ((psa_key_id_t)0x00540001u)

static psa_status_t ready = PSA_ERROR_BAD_STATE;

static int err_of(psa_status_t s)
{
	switch (s) {
	case PSA_SUCCESS:
		return 0;
	case PSA_ERROR_INVALID_SIGNATURE:
	case PSA_ERROR_INVALID_PADDING:
		return -EBADMSG;
	case PSA_ERROR_INVALID_ARGUMENT:
	case PSA_ERROR_NOT_SUPPORTED:
		return -EINVAL;
	case PSA_ERROR_INSUFFICIENT_MEMORY:
		return -ENOMEM;
	case PSA_ERROR_BUFFER_TOO_SMALL:
		return -ENOBUFS;
	default:
		return -EIO;
	}
}

static int b_random(void *ctx, uint8_t *out, size_t len)
{
	ARG_UNUSED(ctx);
	return err_of(psa_generate_random(out, len));
}

static psa_key_attributes_t ecdh_attrs(void)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;

	psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&a, 256);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE);
	psa_set_key_algorithm(&a, PSA_ALG_ECDH);
	return a;
}

static int b_key_generate(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB])
{
	psa_key_attributes_t a = ecdh_attrs();
	psa_key_id_t id = 0;
	size_t n = 0;
	psa_status_t s;

	ARG_UNUSED(ctx);
	s = psa_generate_key(&a, &id);
	if (s != PSA_SUCCESS) {
		return err_of(s);
	}
	s = psa_export_public_key(id, pub, MF_P256_PUB, &n);
	if (s != PSA_SUCCESS || n != MF_P256_PUB) {
		(void)psa_destroy_key(id);
		return s != PSA_SUCCESS ? err_of(s) : -EIO;
	}
	*key = id;
	return 0;
}

static void b_key_destroy(void *ctx, mf_key_t key)
{
	ARG_UNUSED(ctx);
	(void)psa_destroy_key((psa_key_id_t)key);
}

static int b_ecdh(void *ctx, mf_key_t key, const uint8_t peer[MF_P256_PUB], uint8_t out[MF_P256_DH])
{
	size_t n = 0;
	psa_status_t s;

	ARG_UNUSED(ctx);
	s = psa_raw_key_agreement(PSA_ALG_ECDH, (psa_key_id_t)key, peer, MF_P256_PUB, out, MF_P256_DH, &n);
	return s == PSA_SUCCESS && n == MF_P256_DH ? 0 : (s == PSA_SUCCESS ? -EIO : err_of(s));
}

static int b_device_key(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB]);

/* A new Kd: the stored key is destroyed, and the next call makes a fresh one in its place. */
static int b_device_key_renew(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB])
{
	psa_status_t s = psa_destroy_key(MF_DEVICE_KEY_ID);

	if (s != PSA_SUCCESS && s != PSA_ERROR_INVALID_HANDLE && s != PSA_ERROR_DOES_NOT_EXIST) {
		LOG_ERR("device key not destroyed: %d", (int)s);
		return err_of(s);
	}
	return b_device_key(ctx, key, pub);
}

static int b_device_key(void *ctx, mf_key_t *key, uint8_t pub[MF_P256_PUB])
{
	psa_key_attributes_t a = ecdh_attrs();
	psa_key_attributes_t have = PSA_KEY_ATTRIBUTES_INIT;
	psa_status_t s;
	size_t n = 0;

	ARG_UNUSED(ctx);
	s = psa_get_key_attributes(MF_DEVICE_KEY_ID, &have);
	psa_reset_key_attributes(&have);
	if (s == PSA_ERROR_INVALID_HANDLE || s == PSA_ERROR_DOES_NOT_EXIST) {
		/* The first boot: the key is made here, on the recorder, and never leaves it. It is persistent, kept in the trusted storage. */
		psa_key_id_t id;

		psa_set_key_lifetime(&a, PSA_KEY_LIFETIME_PERSISTENT);
		psa_set_key_id(&a, MF_DEVICE_KEY_ID);
		s = psa_generate_key(&a, &id);
		if (s != PSA_SUCCESS) {
			LOG_ERR("device key not made: %d", (int)s);
			return err_of(s);
		}
		LOG_INF("device key made");
	} else if (s != PSA_SUCCESS) {
		LOG_ERR("device key not readable: %d", (int)s);
		return err_of(s);
	}
	s = psa_export_public_key(MF_DEVICE_KEY_ID, pub, MF_P256_PUB, &n);
	if (s != PSA_SUCCESS || n != MF_P256_PUB) {
		return s != PSA_SUCCESS ? err_of(s) : -EIO;
	}
	*key = MF_DEVICE_KEY_ID;
	return 0;
}

static int b_ecdsa_verify(void *ctx, const uint8_t pub[MF_P256_PUB], const uint8_t hash[32], const uint8_t sig[MF_ECDSA_SIG])
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t id = 0;
	psa_status_t s;

	ARG_UNUSED(ctx);
	psa_set_key_type(&a, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&a, 256);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_VERIFY_HASH);
	psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
	s = psa_import_key(&a, pub, MF_P256_PUB, &id);
	if (s != PSA_SUCCESS) {
		return err_of(s);
	}
	s = psa_verify_hash(id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), hash, 32, sig, MF_ECDSA_SIG);
	(void)psa_destroy_key(id);
	return err_of(s);
}

/* One block is at most MF_PORT_MSG_MAX bytes: the scratch holds ciphertext and tag together where the caller's two buffers are not contiguous. */
static uint8_t scratch[MF_PORT_MSG_MAX + MF_GCM_TAG];

static psa_key_id_t aes_key(const uint8_t key[MF_GCM_KEY], psa_key_usage_t usage)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t id = 0;

	psa_set_key_type(&a, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&a, 128);
	psa_set_key_usage_flags(&a, usage);
	psa_set_key_algorithm(&a, PSA_ALG_GCM);
	return psa_import_key(&a, key, MF_GCM_KEY, &id) == PSA_SUCCESS ? id : 0;
}

static int b_gcm_seal(void *ctx, const uint8_t key[MF_GCM_KEY], const uint8_t nonce[MF_GCM_NONCE], const uint8_t *aad, size_t aad_len, const uint8_t *pt,
		      size_t len, uint8_t *ct, uint8_t tag[MF_GCM_TAG])
{
	psa_key_id_t id = aes_key(key, PSA_KEY_USAGE_ENCRYPT);
	bool direct = tag == ct + len;
	uint8_t *out = direct ? ct : scratch;
	size_t n = 0;
	psa_status_t s;

	ARG_UNUSED(ctx);
	if (!id || len > MF_PORT_MSG_MAX) {
		return -EINVAL;
	}
	s = psa_aead_encrypt(id, PSA_ALG_GCM, nonce, MF_GCM_NONCE, aad, aad_len, pt, len, out, len + MF_GCM_TAG, &n);
	(void)psa_destroy_key(id);
	if (s != PSA_SUCCESS || n != len + MF_GCM_TAG) {
		return s != PSA_SUCCESS ? err_of(s) : -EIO;
	}
	if (!direct) {
		memcpy(ct, scratch, len);
		memcpy(tag, scratch + len, MF_GCM_TAG);
	}
	return 0;
}

static int b_gcm_open(void *ctx, const uint8_t key[MF_GCM_KEY], const uint8_t nonce[MF_GCM_NONCE], const uint8_t *aad, size_t aad_len, const uint8_t *ct,
		      size_t len, const uint8_t tag[MF_GCM_TAG], uint8_t *pt)
{
	psa_key_id_t id = aes_key(key, PSA_KEY_USAGE_DECRYPT);
	size_t n = 0;
	psa_status_t s;

	ARG_UNUSED(ctx);
	if (!id || len > MF_PORT_MSG_MAX) {
		return -EINVAL;
	}
	memcpy(scratch, ct, len);
	memcpy(scratch + len, tag, MF_GCM_TAG);
	s = psa_aead_decrypt(id, PSA_ALG_GCM, nonce, MF_GCM_NONCE, aad, aad_len, scratch, len + MF_GCM_TAG, pt, len, &n);
	(void)psa_destroy_key(id);
	return s == PSA_SUCCESS && n == len ? 0 : (s == PSA_ERROR_INVALID_SIGNATURE ? -EBADMSG : err_of(s));
}

int mf_port_crypto_init(mf_crypto_t *c)
{
	ready = psa_crypto_init();
	if (ready != PSA_SUCCESS) {
		LOG_ERR("PSA Crypto did not start: %d", (int)ready);
		return -EIO;
	}
	c->ctx = NULL;
	c->random = b_random;
	c->key_generate = b_key_generate;
	c->key_destroy = b_key_destroy;
	c->ecdh = b_ecdh;
	c->device_key = b_device_key;
	c->device_key_renew = b_device_key_renew;
	c->ecdsa_verify = b_ecdsa_verify;
	c->gcm_seal = b_gcm_seal;
	c->gcm_open = b_gcm_open;
	return 0;
}
