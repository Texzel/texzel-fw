/*
 * Sealed segments. The exact bytes are in docs/sec10-protocol.md; this file is the writer.
 *
 * A sealed segment is a run of store records (the store still frames each one with its 4 byte header):
 *
 *   record 0   the header: what the segment is, and the segment key wrapped to the server and, when a phone is paired, to the phone
 *   record 1.. blocks: about 20 packets of Opus each, sealed with AES-128-GCM under the segment key, and tagged with an HMAC the phone cannot make
 *
 * Key wrap (HPKE Auth mode, RFC 9180, DHKEM(P-256, HKDF-SHA256), HKDF-SHA256, AES-128-GCM). At segment open the recorder draws a random 16 byte
 * segment key `Kseg` and a random 32 byte MAC key `Kmac`, and seals
 *     Kseg || Kmac   to the server key Ks   (HPKE SealAuth with the device key Kd as the sender key)
 *     Kseg           to the phone key Kv    (the same, a second ephemeral key)
 * so the server opens both and the paired phone opens Kseg only. Kmac is the server's alone: the phone can read and play a block but cannot
 * write one the server will accept, which keeps a relay that holds the phone's key from changing audio on its way to the server. The ephemeral
 * private keys and Kseg are gone from the recorder's memory when the segment closes: a stolen recorder cannot open its own card.
 *
 * Plain C: the crypto it needs comes through mf_sec_t (hal/mf_crypto.h).
 */
#ifndef MF_SEAL_H
#define MF_SEAL_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_sec.h"

#define MF_SEAL_MAGIC "TZS1"
#define MF_SEAL_VERSION 1u
#define MF_SEAL_SUITE 1u               /* DHKEM(P-256, HKDF-SHA256), HKDF-SHA256, AES-128-GCM */
#define MF_SEAL_F_VIEWER 0x01u         /* header flag: a wrap for the phone follows the server's */
#define MF_SEAL_ID_MAX 31u             /* longest device id (MF_SEC_ID_MAX less its terminator) */

#define MF_SEAL_HEADER_MAX 296u
#define MF_SEAL_BLOCK_PT 960u          /* plaintext bytes in a block, at most: a record must fit MF_MAX_PACKET (1024) with its 5 byte head and 32 bytes of tags */
#define MF_SEAL_BLOCK_HEAD 5u          /* idx (4, bit 31 = last block) and the packet count (1) */
#define MF_SEAL_BLOCK_TAIL 32u         /* GCM tag (16) and MAC (16) */
#define MF_SEAL_MAC_LEN 16u
#define MF_SEAL_IDX_FINAL 0x80000000u

typedef struct {
    bool active;
    uint8_t kseg[MF_GCM_KEY];
    uint8_t kmac[32];
    uint8_t ids[1 + MF_SEAL_ID_MAX + 8];       /* id_len, id, rec, seq (big endian): the part of every AAD that names the segment */
    uint8_t ids_len;
    uint32_t idx;                              /* the next block */
    uint8_t npk;
    uint16_t pt_len;
    uint8_t pt[MF_SEAL_BLOCK_PT];
    uint8_t out[MF_SEAL_BLOCK_HEAD + MF_SEAL_BLOCK_PT + MF_SEAL_BLOCK_TAIL];
} mf_seal_t;

/* Open a sealed segment: draws the keys, wraps them, writes the header record into `hdr` (MF_SEAL_HEADER_MAX bytes). Returns its length or a
 * negative errno; on an error nothing is left in `z`. */
int mf_seal_begin(mf_seal_t *z, mf_sec_t *sec, uint32_t rec, uint32_t seq, uint8_t *hdr, size_t cap);

/* Add one audio packet. Returns 0 when it was kept for the next block, or the length of a block record ready in z->out (the caller stores it), or a
 * negative errno (-EMSGSIZE for a packet that cannot fit in any block). A packet that does not fit the block in progress closes that block first and
 * starts the next with itself: the returned record is the closed one, and the packet is kept. */
int mf_seal_add(mf_seal_t *z, mf_sec_t *sec, const uint8_t *packet, uint16_t len);

/* The last block (it may carry no packet), with the final flag set. The length of the record in z->out. The keys are wiped. */
int mf_seal_finish(mf_seal_t *z, mf_sec_t *sec);

/* Drop everything (a discarded segment, a failed write). */
void mf_seal_wipe(mf_seal_t *z);

#endif
