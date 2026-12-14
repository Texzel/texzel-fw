/* Base64url without padding (RFC 4648 section 5), for keys and signatures inside the JSON of the relay protocol. */
#ifndef MF_B64U_H
#define MF_B64U_H

#include <stddef.h>

/* Characters needed for `n` bytes, without a terminator. */
#define MF_B64U_LEN(n) (((n) * 4u + 2u) / 3u)

/* Writes the text and a terminator. Returns its length, or -1 when `cap` is too small. */
int mf_b64u_encode(const unsigned char *in, size_t n, char *out, size_t cap);
/* Reads `len` characters. Returns the byte count, or -1 for a character outside the alphabet, padding, or a length no byte count makes. */
int mf_b64u_decode(const char *in, size_t len, unsigned char *out, size_t cap);

#endif
