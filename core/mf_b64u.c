#include "mf_b64u.h"

static const char ALPHA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

int mf_b64u_encode(const unsigned char *in, size_t n, char *out, size_t cap)
{
    size_t o = 0;

    if (cap < MF_B64U_LEN(n) + 1) {
        return -1;
    }
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned)in[i] << 16;
        size_t left = n - i;

        if (left > 1) {
            v |= (unsigned)in[i + 1] << 8;
        }
        if (left > 2) {
            v |= in[i + 2];
        }
        out[o++] = ALPHA[(v >> 18) & 63];
        out[o++] = ALPHA[(v >> 12) & 63];
        if (left > 1) {
            out[o++] = ALPHA[(v >> 6) & 63];
        }
        if (left > 2) {
            out[o++] = ALPHA[v & 63];
        }
    }
    out[o] = '\0';
    return (int)o;
}

static int val(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    return c == '-' ? 62 : c == '_' ? 63 : -1;
}

int mf_b64u_decode(const char *in, size_t len, unsigned char *out, size_t cap)
{
    size_t o = 0;

    if (len % 4 == 1) {
        return -1;
    }
    for (size_t i = 0; i < len; i += 4) {
        unsigned v = 0;
        size_t take = len - i < 4 ? len - i : 4;

        for (size_t k = 0; k < 4; k++) {
            int d = k < take ? val(in[i + k]) : 0;

            if (d < 0) {
                return -1;
            }
            v = (v << 6) | (unsigned)d;
        }
        size_t bytes = take - 1;

        if (o + bytes > cap) {
            return -1;
        }
        out[o++] = (unsigned char)(v >> 16);
        if (bytes > 1) {
            out[o++] = (unsigned char)(v >> 8);
        }
        if (bytes > 2) {
            out[o++] = (unsigned char)v;
        }
        if (take == 2 && (v & 0xffff) != 0) {
            return -1;                 /* the unused bits must be zero: one text for one value */
        }
        if (take == 3 && (v & 0xff) != 0) {
            return -1;
        }
    }
    return (int)o;
}
