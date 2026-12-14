#include "mf_pair.h"

void mf_pair_init(mf_pair_t *p, bool button_down)
{
    *p = (mf_pair_t){.state = MF_PAIR_CLOSED, .prev_down = button_down};
}

uint32_t mf_pair_frame(mf_pair_t *p, bool button_down, bool recording, bool meeting, uint64_t now_ms)
{
    uint32_t ev = 0;
    bool edge = button_down && !p->prev_down;

    p->prev_down = button_down;
    if (!button_down) {
        p->mask = false;
        p->armed = false;
    }
    if (edge) {
        p->down_ms = now_ms;
        p->open_fired = false;
        p->unpair_fired = false;
        if (p->state == MF_PAIR_CONFIRM) {
            if (!p->accepted) {
                p->accepted = true;                    /* the owner's one press accepts the code */
                p->mask = true;
                ev |= MF_PAIR_EV_ACCEPT;
            }
            p->armed = false;
        } else {
            p->armed = !recording && !meeting;         /* a press that ends a memo or a meeting is never a pairing hold */
        }
    }
    if (button_down && p->armed) {
        if (meeting) {
            p->armed = false;                          /* a commanded capture started under the hold */
        } else {
            uint64_t held = now_ms - p->down_ms;

            if (!p->open_fired && held >= MF_PAIR_HOLD_OPEN_MS) {
                p->open_fired = true;
                p->mask = true;
                p->state = MF_PAIR_OPEN;
                p->accepted = false;
                p->deadline_ms = now_ms + MF_PAIR_WINDOW_MS;
                ev |= MF_PAIR_EV_OPENED | MF_PAIR_EV_DROP_CAPTURE;
            }
            if (!p->unpair_fired && held >= MF_PAIR_HOLD_UNPAIR_MS) {
                p->unpair_fired = true;
                p->state = MF_PAIR_CLOSED;
                p->accepted = false;
                ev |= MF_PAIR_EV_UNPAIR | MF_PAIR_EV_CLOSED;
            }
        }
    }
    if (p->state != MF_PAIR_CLOSED && now_ms >= p->deadline_ms) {
        if (p->state == MF_PAIR_CONFIRM) {
            ev |= MF_PAIR_EV_REJECT;                   /* nobody pressed in time, or the pairing never finished */
        }
        p->state = MF_PAIR_CLOSED;
        p->accepted = false;
        ev |= MF_PAIR_EV_CLOSED | MF_PAIR_EV_TIMEOUT;
    }
    if (p->state == MF_PAIR_CONFIRM && !p->accepted && now_ms >= p->remind_ms) {
        p->remind_ms = now_ms + MF_PAIR_REMIND_MS;
        ev |= MF_PAIR_EV_REMIND;
    }
    return ev;
}

bool mf_pair_request(mf_pair_t *p, uint64_t now_ms)
{
    if (p->state != MF_PAIR_OPEN) {
        return false;
    }
    p->state = MF_PAIR_CONFIRM;
    p->accepted = false;
    p->deadline_ms = now_ms + MF_PAIR_CONFIRM_MS;
    p->remind_ms = now_ms;
    return true;
}

uint32_t mf_pair_done(mf_pair_t *p)
{
    if (p->state == MF_PAIR_CLOSED) {
        return 0;
    }
    p->state = MF_PAIR_CLOSED;
    p->accepted = false;
    return MF_PAIR_EV_CLOSED;
}

bool mf_pair_window_open(const mf_pair_t *p)
{
    return p->state != MF_PAIR_CLOSED;
}

bool mf_pair_button(const mf_pair_t *p, bool button_down)
{
    return button_down && !p->mask;
}

uint32_t mf_pair_next_ms(const mf_pair_t *p, uint64_t now_ms)
{
    uint64_t at = UINT64_MAX;

    if (p->prev_down && p->armed) {
        if (!p->open_fired) {
            at = p->down_ms + MF_PAIR_HOLD_OPEN_MS;
        } else if (!p->unpair_fired) {
            at = p->down_ms + MF_PAIR_HOLD_UNPAIR_MS;
        }
    }
    if (p->state != MF_PAIR_CLOSED && p->deadline_ms < at) {
        at = p->deadline_ms;
    }
    if (p->state == MF_PAIR_CONFIRM && !p->accepted && p->remind_ms < at) {
        at = p->remind_ms;
    }
    if (at == UINT64_MAX) {
        return UINT32_MAX;
    }
    return at <= now_ms ? 0u : (uint32_t)(at - now_ms > UINT32_MAX - 1u ? UINT32_MAX - 1u : at - now_ms);
}
