#include "mf_settings.h"

#include <errno.h>
#include <string.h>

#include "mf_crc32.h"

#define HEAD 5u

int mf_settings_encode(const mf_policy_t *p, uint8_t *buf, size_t cap)
{
    int n;
    uint32_t crc;

    if (cap < HEAD + 1) {
        return -1;
    }
    n = mf_policy_json(p, (char *)buf + HEAD, (int)(cap - HEAD));
    if (n < 0) {
        return -1;
    }
    buf[4] = MF_SETTINGS_FORMAT;
    crc = mf_crc32(0, buf + 4, (size_t)n + 1);
    for (int i = 0; i < 4; i++) {
        buf[i] = (uint8_t)(crc >> (8 * i));
    }
    return (int)HEAD + n;
}

int mf_settings_decode(const uint8_t *buf, size_t len, mf_policy_t *out)
{
    uint32_t crc;

    if (len <= HEAD || buf[4] != MF_SETTINGS_FORMAT) {
        return -EBADMSG;
    }
    crc = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
    if (crc != mf_crc32(0, buf + 4, len - 4)) {
        return -EBADMSG;
    }
    return mf_policy_parse((const char *)buf + HEAD, (int)(len - HEAD), out);
}
