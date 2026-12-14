/*
 * Recorded register traces: the stores of one run, as text.
 *
 *   # case <name>
 *   dma <bytes>
 *   M <phase number>
 *   W <offset, hex> <word, hex>
 *
 * A file is a recording of ESP-IDF's driver (idf_record writes them); the tests read them and compare.
 */
#ifndef TRACE_IO_H_
#define TRACE_IO_H_

#include <stddef.h>

#include "cases.h"
#include "register_log.h"

struct trace {
	uint32_t dma_bytes;
	size_t count;
	struct reg_write *entries;      /* malloc'ed */
};

/* The log of the run that just happened */
void trace_capture(struct trace *t, const struct run_result *res);

int trace_save(const struct trace *t, const char *name, const char *path);
int trace_load(struct trace *t, const char *path);
void trace_free(struct trace *t);

/* 0 when equal; otherwise the index of the first entry that differs, plus one (a trace that is a prefix of the other differs at its end) */
size_t trace_diff(const struct trace *a, const struct trace *b);

/* One line saying what an entry is: the register's name where it is known */
void trace_describe(const struct reg_write *w, char *buf, size_t size);

#endif
