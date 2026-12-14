#include "mf_motion.h"

#include <stdlib.h>
#include <string.h>

#define SCALE 16

void mf_motion_init(mf_motion_t *m, const mf_motion_cfg_t *cfg)
{
    memset(m, 0, sizeof(*m));
    m->cfg = cfg ? *cfg : (mf_motion_cfg_t){.on_mg = 120, .off_mg = 60, .hold_ms = 3000, .gravity_tau_ms = 800, .onset_net = 3};
}

bool mf_motion_moving(const mf_motion_t *m, uint64_t now_ms)
{
    return m->moving && now_ms - m->last_move_ms <= m->cfg.hold_ms;
}

uint32_t mf_motion_starts(const mf_motion_t *m)
{
    return m->starts;
}

/* Moves the state to "moving" (or keeps it) and returns true when this is a new start. */
static bool hold(mf_motion_t *m, uint64_t now_ms)
{
    bool start = !mf_motion_moving(m, now_ms);

    m->moving = true;
    m->last_move_ms = now_ms;
    if (start) {
        m->starts++;
    }
    return start;
}

bool mf_motion_wake(mf_motion_t *m, uint64_t now_ms)
{
    return hold(m, now_ms);
}

bool mf_motion_sample(mf_motion_t *m, int x_mg, int y_mg, int z_mg, uint64_t now_ms)
{
    int a[3] = {x_mg, y_mg, z_mg};
    int dyn = 0;
    uint64_t dt = m->have_gravity ? now_ms - m->last_sample_ms : 0;
    int64_t k;       /* the share of the new sample that goes into the gravity estimate, in 1/1024 */
    bool start = false;

    m->last_sample_ms = now_ms;
    if (!m->have_gravity) {
        for (int i = 0; i < 3; i++) {
            m->g[i] = a[i] * SCALE;
        }
        m->have_gravity = true;
        return false;
    }
    for (int i = 0; i < 3; i++) {
        dyn += abs(a[i] - m->g[i] / SCALE);
    }
    k = (int64_t)dt * 1024 / (m->cfg.gravity_tau_ms + dt);
    for (int i = 0; i < 3; i++) {
        m->g[i] += (int32_t)(((int64_t)a[i] * SCALE - m->g[i]) * k / 1024);
    }
    if (dyn >= m->cfg.on_mg) {
        if (m->count < 2u * m->cfg.onset_net) {      /* capped, so a long walk does not hold movement up while the count drains */
            m->count++;
        }
    } else if (m->count) {
        m->count--;
    }
    if (dyn >= m->cfg.off_mg && mf_motion_moving(m, now_ms)) {
        m->last_move_ms = now_ms;                      /* still moving: the hold starts again */
    }
    if (m->count >= m->cfg.onset_net) {
        start = hold(m, now_ms);
    }
    return start;
}
