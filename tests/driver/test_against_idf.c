/* The same comparison as test_register_sequences, with ESP-IDF's driver run live instead of read from the recordings. */
#include <stdio.h>

#include "idf_ref.h"
#include "trace_io.h"

int main(void)
{
	int failures = 0;

	if (!reglog_supported()) {
		printf("skipped: the register log needs x86-64 Linux\n");
		return 77;
	}
	reglog_start();
	for (size_t i = 0; i < case_count; i++) {
		struct run_result r_idf, r_ours;
		struct trace idf, ours;
		size_t d;

		reglog_clear();
		idf_ref_run(&cases[i].cfg, &r_idf);
		trace_capture(&idf, &r_idf);
		reglog_clear();
		ours_run(&cases[i].cfg, &r_ours);
		trace_capture(&ours, &r_ours);
		d = trace_diff(&ours, &idf);
		if (r_idf.error != 0 || r_ours.error != 0 || d != 0 || r_ours.dma_bytes != r_idf.dma_bytes) {
			printf("FAIL %s: ESP-IDF error %d, ours %d, store %zu\n", cases[i].name, r_idf.error, r_ours.error, d);
			failures++;
		} else {
			printf("ok   %s\n", cases[i].name);
		}
		trace_free(&idf);
		trace_free(&ours);
	}
	return failures == 0 ? 0 : 1;
}
