/* Runs ESP-IDF's driver for every case and writes what it did to tests/fixtures/esp32_i2s/<case>.log. Needs -DMF_IDF_SRC (CMakeLists.txt). */
#include <stdio.h>
#include <sys/stat.h>

#include "idf_ref.h"
#include "trace_io.h"

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : MF_FIXTURE_DIR;       /* where the recordings go */
	int failed = 0;

	mkdir(dir, 0755);
	if (!reglog_supported()) {
		printf("the register log needs x86-64 Linux\n");
		return 1;
	}
	reglog_start();
	for (size_t i = 0; i < case_count; i++) {
		char path[512];
		struct run_result res;
		struct trace t;

		reglog_clear();
		idf_ref_run(&cases[i].cfg, &res);
		if (res.error != 0) {
			printf("ESP-IDF refused %s: error %d\n", cases[i].name, res.error);
			failed++;
			continue;
		}
		trace_capture(&t, &res);
		snprintf(path, sizeof(path), "%s/%s.log", dir, cases[i].name);
		if (trace_save(&t, cases[i].name, path) != 0) {
			printf("cannot write %s\n", path);
			failed++;
		} else {
			printf("recorded %s: %zu stores, DMA buffer %u bytes\n", cases[i].name, t.count, t.dma_bytes);
		}
		trace_free(&t);
	}
	return failed == 0 ? 0 : 1;
}
