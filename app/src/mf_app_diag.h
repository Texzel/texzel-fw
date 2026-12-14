/*
 * The logging mode of the application: normal recording plus a compact log of statistics for community testers. Off by default.
 * It is switched on by holding the button while the board starts (two seconds), or from a tester's page over the diagnostics Bluetooth
 * service (control lines L1 and L0, K1 and K0 for audio clips, X to clear, R to export); the choice is kept across a reboot with the log.
 *
 * What is kept is docs/diagnostics.md: per minute counters, battery, connection events and upload timings, reset reasons. Audio only when
 * the owner switched clips on, and never an identifier (core/mf_diag.h). The log lives in a window at the end of the card that the ring
 * never uses (app/src/mf_app.c hides it from the store), saved every ten minutes and on shutdown.
 */
#ifndef MF_APP_DIAG_H
#define MF_APP_DIAG_H

#include <zephyr/sys/atomic.h>

#include "mf_diag.h"
#include "mf_rec.h"
#include "mf_store.h"

typedef struct {
	mf_diag_log_t log;
	uint64_t base;                  /* first sector of the window on the card */
	bool have_window;
	uint64_t t_min_ms;              /* start of the current minute */
	uint64_t clip_at;               /* when to look at the recording that started (a clip is cut from it once it is closed) */
	uint32_t clip_rec, clip_seq, clip_tries;
	bool clip_pending;              /* a recording started that has not been cut a clip from yet */
	uint32_t last_stall;
	uint32_t minutes;
	bool up;
	uint64_t up_ms, xfer_t0;
	uint32_t xfer_bytes, xfer_retries;
	const mf_capability_t *cap;
	atomic_t pending;               /* a control line waiting for the next tick */
} mf_app_diag_t;

#define MF_APP_DIAG_SAVE_MINUTES 10u

/* Loads what the last run saved and writes the boot record. `raw` is the whole card (the window is at its end). */
void mf_app_diag_init(mf_app_diag_t *d, const mf_storage_t *raw, const mf_capability_t *cap, const char *reset);
void mf_app_diag_set(mf_app_diag_t *d, const mf_storage_t *raw, bool enabled, bool clips);
void mf_app_diag_frame(mf_app_diag_t *d, const mf_vad_t *v);
/* After each pass: the minute, the clip, the save. */
void mf_app_diag_tick(mf_app_diag_t *d, uint64_t now_ms, uint32_t events, const mf_rec_t *rec, mf_store_t *store, const mf_storage_t *raw,
		      int mv, int pct, bool charging, const char *adv);
/* Milliseconds to the next deadline of the log, or UINT32_MAX when it has none (logging is off). */
uint32_t mf_app_diag_next_ms(const mf_app_diag_t *d, uint64_t now_ms);
void mf_app_diag_link(mf_app_diag_t *d, uint64_t now_ms, bool up);
void mf_app_diag_sent(mf_app_diag_t *d, uint64_t now_ms, uint32_t bytes, uint32_t retries);
void mf_app_diag_save(mf_app_diag_t *d, const mf_storage_t *raw);
void mf_app_diag_dump(mf_app_diag_t *d, void (*put)(void *ctx, const char *s, size_t n), void *ctx);
/* A control line from the tester's page (called from the Bluetooth thread): applied by the next tick. */
void mf_app_diag_control(mf_app_diag_t *d, const char *line);
/* Hands the Bluetooth control characteristic to this log (a no op without the diagnostics service). */
void mf_app_diag_register(mf_app_diag_t *d);

#endif
