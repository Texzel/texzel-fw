#ifndef MF_TEST_FIXTURE_H
#define MF_TEST_FIXTURE_H

#include <stddef.h>

/* Read a shared fixture (tests/fixtures/<name>) into a static buffer, without its final newline. Fails the test if missing. */
const char *fixture_text(const char *name);

#endif
