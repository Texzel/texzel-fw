/*
 * Signed commands. The exact formats are in docs/sec10-protocol.md.
 *
 * An enrolled recorder (mf_sec_enrolled) runs a command that changes data, starts the microphone or changes the device only when it comes in
 * this envelope, one JSON object, keys in sorted order:
 *
 *   {"cmd":"signed","ctr":N,"exp":T,"iat":T,"kid":"s","m":{"cmd":"capture","on":true,...},"sig":"<base64url, 64 bytes>"}
 *
 * `m` is the ordinary command exactly as the server sent it. The signature is ECDSA P-256 over SHA-256 of
 *
 *   "cmd-sig-v1" 0x00 || kid (1 byte, "s" or "v") || id_len (1 byte) || device id || ctr (8, big endian) || iat (8) || exp (8) || the bytes of `m`
 *
 * so the recorder checks the very bytes it parses, and no JSON rewriting by a relay can change what was signed. Two keys can sign:
 *
 *   "s"  the server key Ks: any command.
 *   "v"  the paired phone's key Kv: only read_segment (a download of audio it can open anyway) and forget_phone (it may remove itself). It
 *        cannot start the microphone, delete, wipe, unpair, set rules or change the keys. A "v" command carries no time (iat and exp are 0).
 *
 * A command is refused when the signature is wrong, the counter is not above the last one accepted from that key (a replay, or an old
 * command), or, for "s", when it has expired. The recorder has no trusted wall clock: it counts time up from the highest `iat` it has ever
 * accepted (kept across reboots) by its own monotonic clock, so a command held back by an attacker cannot be made fresh by changing the
 * time the relay sets. The refusal is the note {"cmd":"<name>","note":"unsigned","reason":"..."} and nothing else happens.
 *
 * Commands that stay link level: offer, mark_sent, ack_priority, release and set_time. They read or are harmless.
 */
#ifndef MF_AUTH_H
#define MF_AUTH_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_proto.h"
#include "mf_sec.h"

#define MF_AUTH_MAX_TTL_S 604800u      /* exp - iat is at most 7 days */
#define MF_AUTH_PREIMAGE_TAG "cmd-sig-v1"

typedef enum {
    MF_AUTH_OK = 0,
    MF_AUTH_NO_SIG,                    /* a plain command that needs a signature (reason "none") */
    MF_AUTH_BAD_FORMAT,                /* an envelope that is not whole ("format") */
    MF_AUTH_NO_KEY,                    /* the key it names is not stored ("no_key"), or the recorder is not enrolled */
    MF_AUTH_BAD_SIG,                   /* ("signature") */
    MF_AUTH_REPLAY,                    /* the counter is not above the last one ("replay") */
    MF_AUTH_EXPIRED,                   /* ("expired") */
    MF_AUTH_ROLE,                      /* the key may not run this command ("role") */
    MF_AUTH_STORE,                     /* the counter could not be saved, so it cannot be trusted across a reboot ("store") */
} mf_auth_err_t;

typedef struct {
    uint8_t role;                      /* 0 for a plain command, else 's' or 'v' */
    const char *inner;                 /* the command text to parse: `m` of an envelope, or the whole message */
    int inner_len;
    uint64_t ctr, iat, exp;
} mf_auth_t;

/*
 * Look at a message from the relay. Not an envelope: 0, with `a->inner` the message itself and role 0. An envelope: its signature, counter
 * and expiry are checked and, when all hold, the counter is saved (before anything runs) and 0 is returned with `a->inner` the command.
 * Otherwise a mf_auth_err_t.
 */
int mf_auth_open(mf_sec_t *s, const char *msg, int len, uint64_t mono_ms, mf_auth_t *a);

/* May this command (a mf_cmd_kind_t) run, given how it came? A recorder that is not enrolled lets everything run. */
mf_auth_err_t mf_auth_allow(const mf_sec_t *s, const mf_auth_t *a, uint8_t cmd_kind);

/* Does this command need a signature from the server key, or either key? 0 none, 1 server, 2 server or phone. */
int mf_auth_need(uint8_t cmd_kind);

const char *mf_auth_reason(mf_auth_err_t e);

#endif
