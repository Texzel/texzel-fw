/*
 * The diagnostics GATT service (docs/diagnostics.md): control lines in, the dump and a throughput stream out. One service, shared
 * by the benchmark image and the logging mode of the main image. It does not advertise and does not own the link: the image's own code
 * does (the benchmark advertises as "texzel-bench", the main image advertises the relay service and a tester's page connects to that).
 */
#ifndef MF_DIAG_GATT_H
#define MF_DIAG_GATT_H

#include <stddef.h>
#include <stdint.h>

/* A control line written by the central (no newline, at most 63 characters). Called from the Bluetooth thread: keep it short. */
typedef void (*mf_diag_ctl_fn)(const char *line, void *ctx);

void mf_diag_gatt_set_handler(mf_diag_ctl_fn fn, void *ctx);

/* The dump text, in pieces of MTU minus 3 on the results characteristic, waiting out a full radio queue. Returns 0 or a negative errno
 * (-ENOTCONN when nobody is connected or subscribed). Blocks the caller, so call it from a thread of its own. */
int mf_diag_gatt_send(const char *text, size_t len);

/* One filler notification for the throughput test: 4 byte counter then zeros, `len` bytes in all. -ENOMEM when the radio queue is full. */
int mf_diag_gatt_stream(uint32_t counter, size_t len);

/* The ATT MTU of the current link (23 when none). */
size_t mf_diag_gatt_mtu(void);

/* Notifications the stack has confirmed as sent since the last call to this function (the stream callback counts them). */
uint32_t mf_diag_gatt_take_sent(void);

#endif
