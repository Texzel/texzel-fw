#include "mf_poweroff.h"

void mf_poweroff_start(mf_poweroff_t *p, uint64_t now_ms)
{
    p->started_ms = now_ms;
    p->up_since_ms = now_ms;
    p->up = false;
}

mf_po_action_t mf_poweroff_poll(mf_poweroff_t *p, bool button_down, uint64_t now_ms)
{
    if (button_down) {
        p->up = false;
        return now_ms - p->started_ms >= MF_PO_JAMMED_MS ? MF_PO_ARM_ON_RELEASE : MF_PO_WAIT;
    }
    if (!p->up) {
        p->up = true;
        p->up_since_ms = now_ms;
    }
    return now_ms - p->up_since_ms >= MF_PO_RELEASE_MS ? MF_PO_ARM_ON_PRESS : MF_PO_WAIT;
}

void mf_poweroff_again(mf_poweroff_t *p)
{
    p->up = false;
}
