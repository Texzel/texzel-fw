#include "fixture.h"

#include <stdio.h>
#include <string.h>

#include "unity.h"

const char *fixture_text(const char *name)
{
    static char bufs[4][65536];
    static int next;
    char *buf = bufs[next++ % 4];
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s", MF_FIXTURE_DIR, name);
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
    size_t n = fread(buf, 1, sizeof(bufs[0]) - 1, f);
    fclose(f);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) {
        n--;
    }
    buf[n] = 0;
    return buf;
}
