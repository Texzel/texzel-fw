#include "mf_app_diag.h"

#include <string.h>

#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>

#include "mf_zephyr.h"
#ifdef CONFIG_MF_DIAG_GATT
#include "mf_diag_gatt.h"
#endif

#define MINUTE_MS 60000u
#define CLIP_DELAY_MS 1500u            /* a recording that started is looked at this late, then every second until it is closed */
#define CLIP_TRIES 1500u               /* about 25 minutes: longer than any segment (10 minutes) */

enum { CTL_ON = 1, CTL_OFF = 2, CTL_CLIPS_ON = 4, CTL_CLIPS_OFF = 8, CTL_CLEAR = 16, CTL_EXPORT = 32 };   /* bits: lines that arrive together all apply, in this order */

/* The log is read by an export on another thread while the application appends: the export holds this, and an append that finds it held
 * is dropped (one record of a log that is being read out, which a tester can live with) rather than making the recorder wait. */
static K_MUTEX_DEFINE(log_mu);

#define TRY_LOG(d, stmt)                                    \
	do {                                                \
		if (k_mutex_lock(&log_mu, K_NO_WAIT) == 0) { \
			stmt;                               \
			k_mutex_unlock(&log_mu);            \
		}                                           \
	} while (0)

static const char *reset_name(void)
{
#ifdef CONFIG_MF_SIM
	return "power";
#else
	uint32_t cause = 0;

	(void)hwinfo_get_reset_cause(&cause);
	(void)hwinfo_clear_reset_cause();
	return (cause & RESET_POR) ? "power" : (cause & RESET_PIN) ? "pin" : (cause & RESET_WATCHDOG) ? "watchdog" :
	       (cause & RESET_SOFTWARE) ? "soft" : (cause & RESET_BROWNOUT) ? "brownout" : "other";
#endif
}

void mf_app_diag_save(mf_app_diag_t *d, const mf_storage_t *raw)
{
	if (d->have_window && d->log.enabled) {
		(void)mf_diag_log_save(&d->log, raw, d->base);
	}
}

void mf_app_diag_init(mf_app_diag_t *d, const mf_storage_t *raw, const mf_capability_t *cap, const char *reset)
{
	uint64_t sectors = raw->sector_count ? raw->sector_count(raw->ctx) : 0;

	memset(d, 0, sizeof(*d));
	d->cap = cap;
	mf_diag_log_init(&d->log);
	if (sectors > 4u * MF_DIAG_WINDOW_SECTORS) {
		d->base = sectors - MF_DIAG_WINDOW_SECTORS;
		d->have_window = true;
		(void)mf_diag_log_load(&d->log, raw, d->base);
	}
	mf_diag_log_boot(&d->log, 0, reset ? reset : reset_name());
	mf_app_diag_save(d, raw);
}

void mf_app_diag_set(mf_app_diag_t *d, const mf_storage_t *raw, bool enabled, bool clips)
{
	bool was = d->log.enabled;

	mf_diag_log_enable(&d->log, enabled, clips);
	if (enabled && !was) {
		mf_diag_log_boot(&d->log, 0, "soft");        /* the log starts with a boot record of its own */
	}
	if (d->have_window) {
		bool keep = d->log.enabled;

		d->log.enabled = true;                       /* the saved flags are written even when they say off */
		(void)mf_diag_log_save(&d->log, raw, d->base);
		d->log.enabled = keep;
	}
}

void mf_app_diag_frame(mf_app_diag_t *d, const mf_vad_t *v)
{
	if (d->log.enabled) {
		mf_diag_log_frame(&d->log, v->last_voiced, v->active, v->last_rejected_band, v->onset_cnt, v->floor_db);
	}
}

void mf_app_diag_link(mf_app_diag_t *d, uint64_t now_ms, bool up)
{
	if (!d->log.enabled) {
		return;
	}
	if (up) {
		d->up = true;
		d->up_ms = now_ms;
		d->xfer_bytes = d->xfer_retries = 0;
		d->xfer_t0 = 0;
		TRY_LOG(d, mf_diag_log_conn(&d->log, (uint32_t)(now_ms / 1000u), true, 0));
	} else if (d->up) {
		d->up = false;
		TRY_LOG(d, mf_diag_log_conn(&d->log, (uint32_t)(now_ms / 1000u), false, (uint32_t)((now_ms - d->up_ms) / 1000u)));
		if (d->xfer_bytes) {
			TRY_LOG(d, mf_diag_log_xfer(&d->log, (uint32_t)(now_ms / 1000u), d->xfer_bytes, (uint32_t)(now_ms - d->xfer_t0), d->xfer_retries));
		}
	}
}

void mf_app_diag_sent(mf_app_diag_t *d, uint64_t now_ms, uint32_t bytes, uint32_t retries)
{
	if (!d->log.enabled) {
		return;
	}
	if (d->xfer_bytes == 0 && bytes) {
		d->xfer_t0 = now_ms;
	}
	d->xfer_bytes += bytes;
	d->xfer_retries += retries;
}

void mf_app_diag_dump(mf_app_diag_t *d, void (*put)(void *ctx, const char *s, size_t n), void *ctx)
{
	char caps[MF_DIAG_LINE / 2];
	mf_diag_out_t o;
	mf_diag_hdr_t h = {.mode = "log", .fw = CONFIG_MF_FW_VERSION, .encoder = mf_port_encoder_name(), .scale = 100,
			   .sim = IS_ENABLED(CONFIG_MF_SIM), .clips = d->log.clips, .reset = "power"};

	if (mf_diag_caps_json(d->cap, caps, sizeof(caps)) < 0) {
		strcpy(caps, "{}");
	}
	h.model = d->cap->model;
	h.board = d->cap->board;
	h.mcu = IS_ENABLED(CONFIG_MF_SIM) ? "native_sim" : CONFIG_SOC;
	h.caps_json = caps;
	mf_diag_out_init(&o, put, ctx);
	k_mutex_lock(&log_mu, K_FOREVER);
	mf_diag_log_dump(&d->log, &o, &h);
	k_mutex_unlock(&log_mu);
}

#ifdef CONFIG_MF_DIAG_GATT
static void export_text(void *ctx, const char *s, size_t n)
{
	ARG_UNUSED(ctx);
	(void)mf_diag_gatt_send(s, n);
}

static mf_app_diag_t *export_d;

static void export_fn(struct k_work *w)
{
	ARG_UNUSED(w);
	mf_app_diag_dump(export_d, export_text, NULL);
}

static K_WORK_DEFINE(export_work, export_fn);

static void on_control_line(const char *line, void *ctx)
{
	mf_app_diag_control(ctx, line);
}
#endif

void mf_app_diag_control(mf_app_diag_t *d, const char *line)
{
	int code = 0;

	if (line[0] == 'L') {
		code = line[1] == '1' ? CTL_ON : CTL_OFF;
	} else if (line[0] == 'K') {
		code = line[1] == '1' ? CTL_CLIPS_ON : CTL_CLIPS_OFF;
	} else if (line[0] == 'X') {
		code = CTL_CLEAR;
	} else if (line[0] == 'R') {
		code = CTL_EXPORT;
	}
	if (code) {
		(void)atomic_or(&d->pending, code);
	}
}

void mf_app_diag_register(mf_app_diag_t *d)
{
#ifdef CONFIG_MF_DIAG_GATT
	export_d = d;
	mf_diag_gatt_set_handler(on_control_line, d);
#else
	ARG_UNUSED(d);
#endif
}

static void apply_control(mf_app_diag_t *d, const mf_storage_t *raw)
{
	int c = (int)atomic_set(&d->pending, 0);

	if (c & CTL_OFF) {
		mf_app_diag_set(d, raw, false, false);
	}
	if (c & CTL_ON) {
		mf_app_diag_set(d, raw, true, d->log.clips);
	}
	if (c & CTL_CLIPS_OFF) {
		mf_app_diag_set(d, raw, d->log.enabled, false);
	}
	if (c & CTL_CLIPS_ON) {
		mf_app_diag_set(d, raw, d->log.enabled, true);
	}
	if (c & CTL_CLEAR) {
		TRY_LOG(d, mf_diag_log_clear(&d->log));
		mf_app_diag_set(d, raw, d->log.enabled, d->log.clips);
	}
#ifdef CONFIG_MF_DIAG_GATT
	if (c & CTL_EXPORT) {
		k_work_submit(&export_work);
	}
#endif
}

void mf_app_diag_tick(mf_app_diag_t *d, uint64_t now_ms, uint32_t events, const mf_rec_t *rec, mf_store_t *store, const mf_storage_t *raw,
		      int mv, int pct, bool charging, const char *adv)
{
	apply_control(d, raw);
	if (!d->log.enabled) {
		d->t_min_ms = now_ms;
		return;
	}
	if ((events & MF_EV_AMBIENT_STARTED) && d->log.clips && !d->clip_pending) {
		d->clip_pending = true;                    /* the first bytes of this recording (its pre-roll and onset) become the clip */
		d->clip_tries = 0;
		d->clip_at = now_ms + CLIP_DELAY_MS;
		d->clip_rec = rec->amb_rec;
		d->clip_seq = rec->amb_seq - 1u;      /* the counter is already past the segment that started */
	}
	if (d->clip_pending && now_ms >= d->clip_at) {
		static uint8_t clip[MF_DIAG_CLIP_MAX];
		int n = mf_store_read(store, d->clip_rec, d->clip_seq, 0, clip, sizeof(clip));

		if (n == -EBUSY && ++d->clip_tries < CLIP_TRIES) {
			d->clip_at = now_ms + 1000u;           /* an open segment cannot be read: ask again once it is closed */
		} else {
			d->clip_pending = false;
			if (n > 0 && d->log.clips) {
				TRY_LOG(d, (void)mf_diag_log_clip(&d->log, (uint32_t)(now_ms / 1000u), "onset", (uint32_t)n * 20u / 84u, clip, (size_t)n));
			}
		}
	}
	if (now_ms - d->t_min_ms >= MINUTE_MS) {
		mf_store_stats_t st;
		uint32_t stall;

		d->t_min_ms += MINUTE_MS;
		mf_store_stats(store, &st);
		stall = st.worst_io_stall_ms > d->last_stall ? st.worst_io_stall_ms : 0u;      /* the worst of this minute, not of all time */
		d->last_stall = st.worst_io_stall_ms;
		TRY_LOG(d, mf_diag_log_minute(&d->log, (uint32_t)(now_ms / 1000u), mv, pct, charging, stall, adv));
		if (++d->minutes % MF_APP_DIAG_SAVE_MINUTES == 0) {
			mf_app_diag_save(d, raw);
		}
	}
}

uint32_t mf_app_diag_next_ms(const mf_app_diag_t *d, uint64_t now_ms)
{
	uint64_t at;

	if (!d->log.enabled) {
		return UINT32_MAX;
	}
	at = d->t_min_ms + MINUTE_MS;
	if (d->clip_pending && d->clip_at < at) {
		at = d->clip_at;
	}
	return at <= now_ms ? 1u : (uint32_t)(at - now_ms);
}
