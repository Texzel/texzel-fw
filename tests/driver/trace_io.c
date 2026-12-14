/* See trace_io.h. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "trace_io.h"

void trace_capture(struct trace *t, const struct run_result *res)
{
	t->dma_bytes = res->dma_bytes;
	t->count = reglog_count();
	t->entries = malloc((t->count ? t->count : 1) * sizeof(struct reg_write));
	memcpy(t->entries, reglog_entries(), t->count * sizeof(struct reg_write));
}

void trace_free(struct trace *t)
{
	free(t->entries);
	t->entries = NULL;
	t->count = 0;
}

int trace_save(const struct trace *t, const char *name, const char *path)
{
	FILE *f = fopen(path, "w");

	if (f == NULL) {
		return -1;
	}
	fprintf(f, "# case %s\n", name);
	fprintf(f, "dma %" PRIu32 "\n", t->dma_bytes);
	for (size_t i = 0; i < t->count; i++) {
		if (t->entries[i].offset == REGLOG_MARK) {
			fprintf(f, "M %" PRIu32 "\n", t->entries[i].value);
		} else {
			fprintf(f, "W %03x %08" PRIx32 "\n", t->entries[i].offset, t->entries[i].value);
		}
	}
	return fclose(f);
}

int trace_load(struct trace *t, const char *path)
{
	FILE *f = fopen(path, "r");
	char line[128];
	size_t cap = 256;

	if (f == NULL) {
		return -1;
	}
	memset(t, 0, sizeof(*t));
	t->entries = malloc(cap * sizeof(struct reg_write));
	while (fgets(line, sizeof(line), f) != NULL) {
		unsigned int off, val;

		if (t->count == cap) {
			cap *= 2;
			t->entries = realloc(t->entries, cap * sizeof(struct reg_write));
		}
		if (sscanf(line, "dma %u", &val) == 1) {
			t->dma_bytes = val;
		} else if (sscanf(line, "M %u", &val) == 1) {
			t->entries[t->count].offset = REGLOG_MARK;
			t->entries[t->count++].value = val;
		} else if (sscanf(line, "W %x %x", &off, &val) == 2) {
			t->entries[t->count].offset = (uint16_t)off;
			t->entries[t->count++].value = val;
		}
	}
	fclose(f);
	return 0;
}

size_t trace_diff(const struct trace *a, const struct trace *b)
{
	size_t n = a->count < b->count ? a->count : b->count;

	for (size_t i = 0; i < n; i++) {
		if (a->entries[i].offset != b->entries[i].offset || a->entries[i].value != b->entries[i].value) {
			return i + 1;
		}
	}
	return a->count == b->count ? 0 : n + 1;
}

static const struct {
	uint16_t offset;
	const char *name;
} names[] = {
	{0x20, "RX_CONF"}, {0x24, "TX_CONF"}, {0x28, "RX_CONF1"}, {0x2c, "TX_CONF1"}, {0x30, "RX_CLKM_CONF"}, {0x34, "TX_CLKM_CONF"},
	{0x38, "RX_CLKM_DIV_CONF"}, {0x3c, "TX_CLKM_DIV_CONF"}, {0x50, "RX_TDM_CTRL"}, {0x54, "TX_TDM_CTRL"}, {0x58, "RX_TIMING"},
	{0x5c, "TX_TIMING"}, {0x60, "LC_HUNG_CONF"}, {0x64, "RXEOF_NUM"}, {0x68, "CONF_SIGLE_DATA"},
};

void trace_describe(const struct reg_write *w, char *buf, size_t size)
{
	if (w == NULL) {
		snprintf(buf, size, "(end of trace)");
	} else if (w->offset == REGLOG_MARK) {
		snprintf(buf, size, "phase %" PRIu32, w->value);
	} else {
		const char *name = "?";

		for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
			if (names[i].offset == w->offset) {
				name = names[i].name;
			}
		}
		snprintf(buf, size, "%s (0x%03x) = 0x%08" PRIx32, name, w->offset, w->value);
	}
}
