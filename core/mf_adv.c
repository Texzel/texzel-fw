#include "mf_adv.h"

static mf_adv_t normal(const mf_policy_t *p, int64_t t)
{
    for (int i = 0; i < p->adv.nsteps; i++) {
        if (t < p->adv.steps[i].until_s) {
            return (mf_adv_t){(uint8_t)(i < 3 ? i : 3), p->adv.steps[i].interval_ms};
        }
    }
    int64_t cycle = (int64_t)p->adv.sleep_on_s + p->adv.sleep_off_s;
    int64_t pos = (t - p->adv.steps[p->adv.nsteps - 1].until_s) % cycle;

    return (mf_adv_t){MF_ADV_SLEEP, pos < p->adv.sleep_on_s ? p->adv.sleep_interval_ms : 0};
}

mf_adv_t mf_adv_at(const mf_policy_t *p, int64_t since_relay_s, int64_t since_reset_s, int64_t since_press_s)
{
    mf_adv_t best = normal(p, since_relay_s < 0 ? 0 : since_relay_s);
    mf_adv_t cand[2];
    int n = 0;

    if (since_reset_s >= 0 && since_reset_s < p->adv.fast_reset_s) {
        cand[n++] = (mf_adv_t){MF_ADV_FAST, p->adv.steps[0].interval_ms};
    }
    if (since_press_s >= 0) {
        for (int i = 0; i < p->ptt.npriority; i++) {
            if (since_press_s < p->ptt.priority[i].until_s) {
                cand[n++] = (mf_adv_t){MF_ADV_PRIORITY, p->ptt.priority[i].interval_ms};   /* once its steps run out, the normal schedule resumes */
                break;
            }
        }
    }
    for (int i = 0; i < n; i++) {
        /* the fastest live interval wins; a pending memo never reaches a radio off gap while its steps last */
        bool better = best.interval_ms == 0 || cand[i].interval_ms < best.interval_ms ||
                      (cand[i].interval_ms == best.interval_ms && cand[i].phase == MF_ADV_PRIORITY);
        if (better) {
            best = cand[i];
        }
    }
    return best;
}

const char *mf_adv_phase_name(uint8_t phase)
{
    static const char *const names[] = {"fast", "quick", "normal", "slow", "sleep", "priority", "held"};

    return phase < 7 ? names[phase] : "?";
}

uint8_t mf_adv_rank(uint32_t memos, uint32_t context, uint32_t backlog, bool pressure)
{
    if (memos > 0) {
        return MF_ADV_RANK_MEMO;
    }
    if (context > 0) {
        return MF_ADV_RANK_CONTEXT;
    }
    if (backlog > 0) {
        return pressure ? MF_ADV_RANK_PRESSURE : MF_ADV_RANK_BACKLOG;
    }
    return MF_ADV_RANK_NOTHING;
}

int mf_adv_mfg(int holder, uint32_t memos, uint32_t context, uint32_t backlog, bool pressure, uint8_t *out)
{
    out[0] = MF_ADV_MFG_LEN - 1;
    out[1] = 0xFF;                           /* manufacturer specific data */
    out[2] = 0xFF;                           /* company id 0xFFFF, little endian */
    out[3] = 0xFF;
    out[4] = 1;                              /* layout version */
    out[5] = holder < 0 ? 0xFF : (uint8_t)holder;
    out[6] = mf_adv_rank(memos, context, backlog, pressure);
    return MF_ADV_MFG_LEN;
}

void mf_adv_mfg_hide(uint8_t *mfg)
{
    mfg[5] = 0xFF;                           /* holder: none */
    mfg[6] = MF_ADV_RANK_NOTHING;
}
