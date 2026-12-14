/*
 * The recorder's keys (docs/sec10-protocol.md): who it seals to, whose commands it obeys, and the state that stops a replay.
 *
 *   device key Kd      P-256, made on the recorder (hal/mf_crypto.h device_key), the private half never leaves the key store. Its public
 *                      half is what the server and the app use to check that audio came from this recorder (HPKE Auth mode).
 *   server key Ks      the public half of the key the server seals nothing with but signs commands with: it is both the key audio is sealed
 *                      to (the server opens it) and the key whose signature a protected command needs. One key, one owner: the server.
 *   viewer key Kv      the public half of the paired phone's key. Audio is also sealed to it, so the phone can play a memo before the
 *                      server has it (phone preview is always allowed). The phone's key can only open
 *                      audio and sign its own downloads and its own "forget me". It signs nothing else (core/mf_auth.h).
 *
 * Until a server key is stored the recorder is not enrolled: it seals nothing and takes every command as before. Enrollment is a cable
 * step (or the pairing window plus the cable), see mf_enroll_line.
 *
 * What is kept across a reboot (one blob through the HAL's key value store, 160 bytes, behind a CRC):
 *   [0..3] crc32 of the rest, [4] format 1, [5] flags (bit 0 server key, bit 1 viewer key), [6..70] Ks, [71..135] Kv,
 *   [136..143] ctr_s, [144..151] ctr_v, [152..159] trust_s (all little endian).
 */
#ifndef MF_SEC_H
#define MF_SEC_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_crypto.h"
#include "mf_hal.h"

#define MF_SEC_ID_MAX 32               /* device id, with its terminator (the bound of the relay protocol, MF_ID_MAX) */
#define MF_SEC_STATE_LEN 160u
#define MF_SEC_FORMAT 1u
#define MF_KID_LEN 4u                  /* the first four bytes of SHA-256 of a public key name it */

typedef struct mf_sec {
    const mf_crypto_t *cr;
    const mf_kv_t *kv;                 /* NULL, or with no write function: nothing survives a reboot, and a command is refused (see mf_auth_commit) */
    char device_id[MF_SEC_ID_MAX];
    mf_key_t dev_key;
    uint8_t dev_pub[MF_P256_PUB];
    bool dev_ok;
    bool kd_fresh;                     /* this enrolment already has a new Kd: a second hello in it does not make another (mf_enroll_line) */
    uint8_t server_pub[MF_P256_PUB];
    uint8_t viewer_pub[MF_P256_PUB];
    bool has_server, has_viewer;
    uint64_t ctr_s, ctr_v;             /* the highest counter accepted from each key */
    uint64_t trust_s;                  /* the highest `iat` an accepted command carried: the recorder's only trusted time */
    uint64_t trust_mono_ms;            /* the recorder's monotonic clock when trust_s was last raised */
    uint8_t kid_d[MF_KID_LEN], kid_s[MF_KID_LEN], kid_v[MF_KID_LEN];
} mf_sec_t;

void mf_sec_init(mf_sec_t *s, const mf_crypto_t *cr, const mf_kv_t *kv, const char *device_id);
/* Makes or loads the device key and reads the saved state. A blob that fails its CRC is a blank state (not enrolled). 0, or the error of the key store. */
int mf_sec_start(mf_sec_t *s);

bool mf_sec_enrolled(const mf_sec_t *s);       /* a server key is stored */
bool mf_sec_sealing(const mf_sec_t *s);        /* enrolled, and the device key is there: new segments are sealed */

void mf_sec_kid(const uint8_t pub[MF_P256_PUB], uint8_t kid[MF_KID_LEN]);
bool mf_sec_point_ok(const mf_sec_t *s, const uint8_t pub[MF_P256_PUB]);

/* Store Ks, and Kv when given, and save. A different Ks starts the counters again. -EINVAL for a point that is not on the curve, or the save error. */
int mf_sec_set_server(mf_sec_t *s, const uint8_t server[MF_P256_PUB], const uint8_t *viewer);
/* Store (or, with NULL, forget) Kv. */
int mf_sec_set_viewer(mf_sec_t *s, const uint8_t *viewer);
/* Write the state through the HAL. 0, or -ENOTSUP when there is no store, or its error. */
int mf_sec_save(mf_sec_t *s);
/* Make a new device key Kd and drop the old one (docs/sec10-protocol.md section 7). mf_enroll_line does it on the first `hello` of every enrolment, so a Kd that was stolen
 * before stops being the key of this recorder, and the `hello` answer carries the new key. 0, or an error (the old key is kept when the backend has no renew). */
int mf_sec_renew_device_key(mf_sec_t *s);

/*
 * Enrollment over the cable (the out of band channel: the recorder is in the owner's hands). One JSON object per line, answered by one:
 *   {"enroll":"hello"}                            ->  {"enrolled":bool,"id":"...","kid":"<8 hex>","proto":1,"pub":"<b64url Kd>","viewer":bool}
 *   {"enroll":"set","server":"<b64url>","viewer":"<b64url>"}   (viewer optional)
 *                                                  ->  {"enroll":"set","ok":true,"kid":"<8 hex>"}  or  {"enroll":"set","ok":false,"why":"locked"|"key"|"save"}
 * `set` works while the recorder is not enrolled, or while the pairing window is open (the owner held the button), so a thief with a cable
 * cannot move an enrolled recorder to a new server. Returns the length of the reply, or -1 when the line is not an enrollment request.
 */
int mf_enroll_line(mf_sec_t *s, const char *line, int len, bool window_open, char *out, int cap);

#endif
