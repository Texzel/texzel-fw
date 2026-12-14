/*
 * The cable path of enrollment: the serial console of a build that has one (MF_SERIAL=1, the board's USB serial port). A tool writes one JSON
 * line, the application answers with one (core/mf_sec.h, mf_enroll_line). Release images have no serial console: they enroll through the pairing window.
 *
 * A thread reads the lines and hands them to the application loop, which owns the keys; the reply is written by the loop through mf_port_enroll_reply.
 */
#include <string.h>

#include <zephyr/console/console.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "mf_zephyr.h"

#define LINE_MAX_BYTES 400

static mf_port_enroll_cb_t handler;
static void *handler_ctx;

static void reader(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	console_getline_init();
	for (;;) {
		char *line = console_getline();

		if (line && handler && strlen(line) < LINE_MAX_BYTES && strstr(line, "\"enroll\"")) {
			handler(line, strlen(line), handler_ctx);
		}
	}
}

K_THREAD_DEFINE(mf_enroll_thread, 1024, reader, NULL, NULL, NULL, K_LOWEST_APPLICATION_THREAD_PRIO, 0, 0);

void mf_port_enroll_set_handler(mf_port_enroll_cb_t cb, void *ctx)
{
	handler_ctx = ctx;
	handler = cb;
}

void mf_port_enroll_reply(const char *text, size_t len)
{
	printk("%.*s\n", (int)len, text);
}
