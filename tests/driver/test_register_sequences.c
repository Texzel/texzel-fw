/*
 * Our hardware layer against what ESP-IDF's driver did for the same configuration (recorded in tests/fixtures/esp32_i2s/).
 * Same stores, same order, same DMA buffer size.
 */
#include <stdio.h>
#include <string.h>

#include "trace_io.h"

static int failures;

static void check(const struct case_def *c, const char *dir)
{
	char path[512], a[96], b[96];
	struct run_result res;
	struct trace ours, golden;
	size_t d;

	snprintf(path, sizeof(path), "%s/%s.log", dir, c->name);
	if (trace_load(&golden, path) != 0) {
		printf("FAIL %s: no recording at %s\n", c->name, path);
		failures++;
		return;
	}
	reglog_clear();
	ours_run(&c->cfg, &res);
	trace_capture(&ours, &res);
	d = trace_diff(&ours, &golden);
	if (res.error != 0 || d != 0 || ours.dma_bytes != golden.dma_bytes) {
		if (d != 0) {
			trace_describe(d <= ours.count ? &ours.entries[d - 1] : NULL, a, sizeof(a));
			trace_describe(d <= golden.count ? &golden.entries[d - 1] : NULL, b, sizeof(b));
			printf("FAIL %s: store %zu differs\n  ours:    %s\n  esp-idf: %s\n", c->name, d, a, b);
		} else {
			printf("FAIL %s: error %d, DMA buffer %u bytes, ESP-IDF's %u\n", c->name, res.error, ours.dma_bytes, golden.dma_bytes);
		}
		failures++;
	} else {
		printf("ok   %s (%zu stores, DMA buffer %u bytes)\n", c->name, ours.count, ours.dma_bytes);
	}
	trace_free(&ours);
	trace_free(&golden);
}

/* The directory of the recordings: the checked in ones, or the one named on the command line (ESP-IDF recorded just now) */
int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : MF_FIXTURE_DIR;

	if (!reglog_supported()) {
		printf("skipped: the register log needs x86-64 Linux\n");
		return 77;
	}
	reglog_start();
	for (size_t i = 0; i < case_count; i++) {
		check(&cases[i], dir);
	}
	printf("%zu cases, %d failed\n", case_count, failures);
	return failures == 0 ? 0 : 1;
}
