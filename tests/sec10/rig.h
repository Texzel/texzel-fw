/* Shared helpers of the sealed audio tests: a key value store in RAM, and the vectors of tests/sec10/vectors.txt. Header only, test code. */
#ifndef SEC10_RIG_H
#define SEC10_RIG_H

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mf_hal.h"
#include "tb_crypto.h"
#include "unity.h"

/* ---- a key value store that keeps its blob in RAM, and can be told to fail or to be forgotten */
typedef struct {
    uint8_t blob[512];
    int len;                    /* -1: nothing stored */
    int writes;
    int fail;                   /* a write returns this error when it is not 0 */
    mf_kv_t kv;
} ramkv_t;

static int ramkv_read(void *ctx, uint8_t *buf, size_t cap)
{
    ramkv_t *k = ctx;

    if (k->len < 0) {
        return -ENOENT;
    }
    if ((size_t)k->len > cap) {
        return -E2BIG;
    }
    memcpy(buf, k->blob, (size_t)k->len);
    return k->len;
}

static int ramkv_write(void *ctx, const uint8_t *buf, size_t len)
{
    ramkv_t *k = ctx;

    if (k->fail) {
        return k->fail;
    }
    memcpy(k->blob, buf, len);
    k->len = (int)len;
    k->writes++;
    return 0;
}

static int ramkv_erase(void *ctx)
{
    ((ramkv_t *)ctx)->len = -1;
    return 0;
}

static void ramkv_init(ramkv_t *k)
{
    memset(k, 0, sizeof(*k));
    k->len = -1;
    k->kv = (mf_kv_t){.ctx = k, .read = ramkv_read, .write = ramkv_write, .erase = ramkv_erase};
}

/* ---- the vectors */
static char *vec_text(void)
{
    static char *text;

    if (!text) {
        FILE *f = fopen(MF_SEC10_DIR "/vectors.txt", "rb");
        long n;

        TEST_ASSERT_NOT_NULL_MESSAGE(f, "tests/sec10/vectors.txt is missing");
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = malloc((size_t)n + 2);
        TEST_ASSERT_EQUAL_INT((int)n, (int)fread(text + 1, 1, (size_t)n, f));
        text[0] = '\n';
        text[n + 1] = '\0';
        fclose(f);
    }
    return text;
}

/* The value text of `name`; fails the test when it is missing. Not terminated: use vec_len. */
static const char *vec_find(const char *name, size_t *len)
{
    char key[64];
    char *p;
    size_t n;

    snprintf(key, sizeof(key), "\n%s = ", name);
    p = strstr(vec_text(), key);
    TEST_ASSERT_NOT_NULL_MESSAGE(p, name);
    p += strlen(key);
    n = strcspn(p, "\n");
    *len = n;
    return p;
}

__attribute__((unused)) static size_t vec_hex(const char *name, uint8_t *out, size_t cap)
{
    size_t n;
    const char *p = vec_find(name, &n);
    char *tmp = malloc(n + 1);
    size_t r;

    memcpy(tmp, p, n);
    tmp[n] = '\0';
    r = tb_hex(tmp, out, cap);
    free(tmp);
    return r;
}

__attribute__((unused)) static int vec_int(const char *name)
{
    size_t n;

    return atoi(vec_find(name, &n));
}

#endif
