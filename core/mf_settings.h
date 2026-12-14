/*
 * What survives a reboot: the recording rules the relay last sent, which are the gesture mode (tap to talk or push to talk), the
 * upload policy, the speech detector's tuning and the advertising schedule overrides (and the storage thresholds that travel with them).
 * They are one `policy` message, so what is kept is that message: the canonical JSON text of the shared protocol, behind a CRC and a
 * format byte. Reading it back goes through the same parser, with the same ranges, as a policy that arrives over the air, so a damaged,
 * truncated or future record is refused and the defaults (or the last good policy) stay in force.
 *
 *     [0..3]  u32  CRC 32 IEEE of everything after it, little endian
 *     [4]     u8   format, 1
 *     [5..]        the policy JSON (mf_policy_json), no terminator
 *
 * The bytes go through the optional persistent store of the HAL (hal/mf_hal.h, mf_kv_t); a board or a test that has none simply forgets
 * at a reboot, as before.
 */
#ifndef MF_SETTINGS_H
#define MF_SETTINGS_H

#include <stddef.h>
#include <stdint.h>

#include "mf_proto.h"

#define MF_SETTINGS_FORMAT 1u
#define MF_SETTINGS_MAX 1536u

/* The length written, or -1 if it does not fit. */
int mf_settings_encode(const mf_policy_t *p, uint8_t *buf, size_t cap);
/* 0, -EBADMSG for a record that is short, of another format or whose CRC does not match, -EINVAL for a policy the schema refuses. */
int mf_settings_decode(const uint8_t *buf, size_t len, mf_policy_t *out);

#endif
