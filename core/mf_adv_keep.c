#include "mf_adv_keep.h"

#include <string.h>

void mf_adv_keep_init(mf_adv_keep_t *k, const mf_adv_keep_ops_t *ops)
{
    memset(k, 0, sizeof(*k));
    k->ops = *ops;
}

static int apply(mf_adv_keep_t *k)
{
    mf_adv_result_t r;

    if (k->running) {
        k->ops.stop(k->ops.ctx);
        k->running = false;
    }
    k->retry = false;
    if (k->wanted_ms == 0 || k->link) {
        return 0;
    }
    r = k->ops.start(k->ops.ctx, k->wanted_ms);
    if (r == MF_ADV_OK) {
        k->running = true;
        return 0;
    }
    if (r == MF_ADV_BUSY) {
        k->retry = true;
        return 0;
    }
    return -1;
}

int mf_adv_keep_want(mf_adv_keep_t *k, uint32_t interval_ms)
{
    k->wanted_ms = interval_ms;
    return apply(k);
}

void mf_adv_keep_connected(mf_adv_keep_t *k)
{
    k->link = true;
    k->running = false;                       /* a connectable advertisement ends with the connection */
    k->retry = false;
}

void mf_adv_keep_disconnected(mf_adv_keep_t *k)
{
    k->link = false;
    k->retry = k->wanted_ms != 0;             /* wait for the recycle, and let the timer cover a lost callback */
}

void mf_adv_keep_recycled(mf_adv_keep_t *k)
{
    if (!k->link && !k->running) {
        (void)apply(k);
    }
}

bool mf_adv_keep_retry_pending(const mf_adv_keep_t *k)
{
    return k->retry;
}

void mf_adv_keep_retry(mf_adv_keep_t *k)
{
    if (k->retry && !k->link && !k->running) {
        (void)apply(k);
    }
}

bool mf_adv_keep_running(const mf_adv_keep_t *k)
{
    return k->running;
}
