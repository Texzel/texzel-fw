#include "mf_micsleep.h"

#include <math.h>
#include <string.h>

#define LEVEL_MAX 15                    /* the hardware's codes 0 to 15: 60 dB SPL to 97.5 dB SPL */
#define RETRY_SLOW_MS 2000u             /* after three failed restarts the tries go on, slower: a deaf recorder is never left */
#define RETRY_FAST_TRIES 3u

void mf_ms_cfg_default(mf_ms_cfg_t *c)
{
    *c = (mf_ms_cfg_t){.hold_ms = 15000u, .hold_max_ms = 600000u, .safety_ms = 600000u, .learn_frames = 500u, .immediate_ms = 1000u,
                       .retry_ms = 500u, .stuck_n = 3, .bias_max = 4, .margin_db10 = 120, .max_spl_db10 = 750,
                       .spl_offset_db10 = 1380};
}

void mf_ms_init(mf_ms_t *m, const mf_ms_cfg_t *cfg, uint64_t now_ms)
{
    memset(m, 0, sizeof(*m));
    if (cfg) {
        m->cfg = *cfg;
    } else {
        mf_ms_cfg_default(&m->cfg);
    }
    if (m->cfg.hold_ms == 0) {
        m->cfg.hold_ms = 1000u;
    }
    if (m->cfg.hold_max_ms < m->cfg.hold_ms) {
        m->cfg.hold_max_ms = m->cfg.hold_ms;
    }
    m->hold_ms = m->cfg.hold_ms;
    m->last_sound_ms = now_ms;
    m->awake_since_ms = now_ms;
    m->floor_db = -96.0f;
}

int mf_ms_level_spl_db10(uint8_t code)
{
    return 600 + 25 * (int)code;
}

int mf_ms_level_for(const mf_ms_cfg_t *c, float floor_db, uint8_t bias)
{
    double spl10 = (double)floor_db * 10.0 + c->spl_offset_db10 + c->margin_db10 + 25.0 * bias;
    double steps = (spl10 - 600.0) / 25.0;
    int code = steps <= 0.0 ? 0 : (int)ceil(steps - 1e-6);

    if (code > LEVEL_MAX || mf_ms_level_spl_db10((uint8_t)code) > c->max_spl_db10) {
        return -1;
    }
    return code;
}

/* A wake that held no speech: listen a little less (the threshold rises a step). When the sleep did not pay for itself (it was shorter than the
 * hold it followed) and the detector heard nothing in the wake either (a rumble only the hardware hears), wait longer next time. A sleep that did
 * pay never lengthens the hold, and it halves a hold that had grown: a hold longer than the time between two sounds would keep the microphone
 * awake for good. */
static void back_off(mf_ms_t *m, bool flapped)
{
    uint64_t h = (uint64_t)m->hold_ms * 2u;

    if (flapped) {
        m->hold_ms = h > m->cfg.hold_max_ms ? m->cfg.hold_max_ms : (uint32_t)h;
    } else if (m->hold_ms > m->cfg.hold_ms) {
        m->hold_ms = m->hold_ms / 2u < m->cfg.hold_ms ? m->cfg.hold_ms : m->hold_ms / 2u;
    }
    if (m->bias < m->cfg.bias_max) {
        m->bias++;
    }
}

static void reset_backoff(mf_ms_t *m)
{
    m->hold_ms = m->cfg.hold_ms;
    m->bias = 0;
    m->immediate_streak = 0;
}

void mf_ms_frame(mf_ms_t *m, bool voiced, bool active, float floor_db, uint32_t frames_heard, uint64_t now_ms)
{
    if (m->state != MF_MS_LISTEN) {
        return;
    }
    m->floor_db = floor_db;
    m->floor_ok = frames_heard >= m->cfg.learn_frames;
    if (voiced || active) {
        m->last_sound_ms = now_ms;                      /* any voiced frame holds the sleep off, a clap too */
        m->win_voiced = true;
    }
    if (active) {                                       /* but only speech (the detector started a recording) is a wake that was worth it */
        m->awake_since_ms = now_ms;
        if (!m->win_speech && m->pending_class) {
            m->stats.wakes_speech++;
            m->pending_class = false;
        }
        m->win_speech = true;
        reset_backoff(m);
    }
}

static mf_ms_act_t wake(mf_ms_t *m, mf_ms_wake_t kind, uint64_t now_ms)
{
    m->wake_kind = kind;
    m->state = MF_MS_WAKING;
    m->retry_at_ms = now_ms;
    return MF_MS_ACT_WAKE;
}

/* The sleep did not hold: sound at once, or the pin was already high. Enough of these in a row is a stuck pin. */
static void immediate(mf_ms_t *m)
{
    m->stats.immediate++;
    back_off(m, true);
    if (++m->immediate_streak >= m->cfg.stuck_n && m->why == MF_MS_WHY_NONE) {
        m->stats.stuck++;
        m->why = MF_MS_WHY_WAKE_STUCK;                  /* give up: it listens all the time until the next start, and the health data says why */
    }
}

mf_ms_act_t mf_ms_step(mf_ms_t *m, const mf_ms_in_t *in, uint64_t now_ms)
{
    switch (m->state) {
    case MF_MS_LISTEN: {
        int level;

        if (in->busy || in->button || !m->floor_ok) {
            m->last_sound_ms = now_ms;                  /* the hold starts when the recorder is free again */
            if (in->busy || in->button) {
                m->awake_since_ms = now_ms;
            }
            return MF_MS_ACT_NONE;
        }
        if (m->why != MF_MS_WHY_NONE || now_ms - m->last_sound_ms < m->hold_ms) {
            return MF_MS_ACT_NONE;
        }
        level = mf_ms_level_for(&m->cfg, m->floor_db, m->bias);
        if (level < 0) {                                /* too loud for the hardware to tell speech from the place */
            if (now_ms - m->awake_since_ms >= m->cfg.safety_ms) {
                reset_backoff(m);                       /* a raised threshold is forgotten after a while: the place may have changed */
                m->awake_since_ms = now_ms;
            }
            return MF_MS_ACT_NONE;
        }
        if (m->pending_class) {                         /* the last sound wake ended with no speech in it */
            m->stats.wakes_empty++;
            m->pending_class = false;
            back_off(m, !m->win_voiced && m->last_sleep_ms < m->hold_ms);
            level = mf_ms_level_for(&m->cfg, m->floor_db, m->bias);
            if (level < 0) {
                return MF_MS_ACT_NONE;                  /* the raised threshold is past what is worth sleeping at */
            }
        }
        m->level = (uint8_t)level;
        m->state = MF_MS_ENTERING;
        return MF_MS_ACT_SLEEP;
    }
    case MF_MS_ASLEEP:
        if (in->busy) {
            return wake(m, MF_MS_WAKE_BUSY, now_ms);
        }
        if (in->button) {
            return wake(m, MF_MS_WAKE_BUTTON, now_ms);
        }
        if (in->wake_pin) {
            if (now_ms - m->asleep_since_ms < m->cfg.immediate_ms) {
                immediate(m);
                return wake(m, MF_MS_WAKE_IMMEDIATE, now_ms);
            }
            m->immediate_streak = 0;                    /* a sleep that held: the pin is not stuck */
            return wake(m, MF_MS_WAKE_SOUND, now_ms);
        }
        if (now_ms - m->asleep_since_ms >= m->cfg.safety_ms) {
            return wake(m, MF_MS_WAKE_SAFETY, now_ms);
        }
        return MF_MS_ACT_NONE;
    case MF_MS_WAKING:
        if (now_ms >= m->retry_at_ms) {
            return MF_MS_ACT_WAKE;
        }
        return MF_MS_ACT_NONE;
    case MF_MS_ENTERING:
    default:
        return MF_MS_ACT_NONE;
    }
}

void mf_ms_entered(mf_ms_t *m, bool ok, bool wake_seen, uint64_t now_ms)
{
    if (m->state != MF_MS_ENTERING) {
        return;
    }
    if (!ok) {
        m->why = MF_MS_WHY_SETUP_FAILED;                /* back to listening for good; the port has left the microphone running, or the wake restarts it */
        m->slept = false;
        (void)wake(m, MF_MS_WAKE_NONE, now_ms);
        return;
    }
    m->stats.sleeps++;
    m->slept = true;
    m->asleep_since_ms = now_ms;
    m->state = MF_MS_ASLEEP;
    if (wake_seen) {                                    /* sound during the entry, or a stuck pin: the next step is a wake */
        immediate(m);
        (void)wake(m, MF_MS_WAKE_IMMEDIATE, now_ms);
    }
}

void mf_ms_woke(mf_ms_t *m, bool ok, uint64_t now_ms)
{
    if (m->state != MF_MS_WAKING) {
        return;
    }
    if (!ok) {
        m->stats.wake_fail++;
        m->wake_tries++;
        if (m->wake_tries >= RETRY_FAST_TRIES && m->why == MF_MS_WHY_NONE) {
            m->why = MF_MS_WHY_WAKE_FAILED;             /* the microphone is wedged: no more sleeping, and the supervisor sees a recorder that should run and does not */
        }
        m->retry_at_ms = now_ms + (m->wake_tries >= RETRY_FAST_TRIES ? RETRY_SLOW_MS : m->cfg.retry_ms);
        return;
    }
    if (m->slept) {
        m->last_sleep_ms = now_ms - m->asleep_since_ms > UINT32_MAX ? UINT32_MAX : (uint32_t)(now_ms - m->asleep_since_ms);
        m->stats.asleep_ms += now_ms - m->asleep_since_ms;
        m->slept = false;
    }
    m->wake_tries = 0;
    m->state = MF_MS_LISTEN;
    m->last_sound_ms = now_ms;                          /* a grace of one hold. This is not speech: only a voiced frame is */
    m->awake_since_ms = now_ms;
    m->win_speech = false;
    m->win_voiced = false;
    m->pending_class = false;
    switch (m->wake_kind) {
    case MF_MS_WAKE_SOUND:
        m->pending_class = true;                        /* counted as speech or as empty when the window ends */
        break;
    case MF_MS_WAKE_BUTTON:
        m->press_latched = true;
        m->stats.wakes_other++;
        break;
    case MF_MS_WAKE_BUSY:
    case MF_MS_WAKE_SAFETY:
        m->stats.wakes_other++;
        break;
    default:
        break;
    }
    if (m->wake_kind == MF_MS_WAKE_SAFETY) {
        reset_backoff(m);                               /* the place is looked at again with a fresh mind */
    }
}

bool mf_ms_button(mf_ms_t *m, bool down)
{
    bool r = down || m->press_latched;

    m->press_latched = false;
    return r;
}

bool mf_ms_asleep(const mf_ms_t *m)
{
    return m->state == MF_MS_ASLEEP;
}

mf_ms_why_t mf_ms_off_because(const mf_ms_t *m)
{
    return m->why;
}

const char *mf_ms_why_name(mf_ms_why_t why)
{
    switch (why) {
    case MF_MS_WHY_SETUP_FAILED:
        return "setup_failed";
    case MF_MS_WHY_WAKE_FAILED:
        return "wake_failed";
    case MF_MS_WHY_WAKE_STUCK:
        return "wake_stuck";
    default:
        return "";
    }
}

uint64_t mf_ms_asleep_ms(const mf_ms_t *m, uint64_t now_ms)
{
    return m->stats.asleep_ms + (m->slept && now_ms > m->asleep_since_ms ? now_ms - m->asleep_since_ms : 0u);
}

uint32_t mf_ms_next_ms(const mf_ms_t *m, uint64_t now_ms)
{
    uint64_t at;

    switch (m->state) {
    case MF_MS_ASLEEP:
        at = m->asleep_since_ms + m->cfg.safety_ms;
        break;
    case MF_MS_WAKING:
        at = m->retry_at_ms;
        break;
    default:
        return UINT32_MAX;
    }
    return at <= now_ms ? 1u : (uint32_t)(at - now_ms > UINT32_MAX - 1u ? UINT32_MAX - 1u : at - now_ms);
}
