/*
 * Keeping the device advertising .
 *
 * A Bluetooth host stack releases a connection object some time after it reports the disconnect (Zephyr: the `recycled` callback). Until
 * then a one connection device has no room to advertise, and an advertising start is refused for lack of memory. Starting in the
 * disconnect callback therefore fails, and if nothing starts it again the device stays dark until the interval changes.
 *
 * This module is the rule, with the stack behind two functions:
 *   - the interval the core wants is remembered, and applied when there is no link;
 *   - a start the stack refuses for lack of room (MF_ADV_BUSY) is tried again when the stack says the connection was recycled, and
 *     also on a timer (mf_adv_keep_retry_pending says when the port must arm it), so a lost callback cannot leave the device dark;
 *   - a start that fails for any other reason (MF_ADV_FAILED) is not retried by the timer, and is returned to the caller.
 *
 * Plain C, no platform header. Not thread safe: the port calls it with its own lock held.
 */
#ifndef MF_ADV_KEEP_H
#define MF_ADV_KEEP_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MF_ADV_OK = 0,
    MF_ADV_BUSY = 1,                          /* the stack has no room now (the old connection is not recycled yet) */
    MF_ADV_FAILED = 2,
} mf_adv_result_t;

typedef struct {
    mf_adv_result_t (*start)(void *ctx, uint32_t interval_ms);
    void (*stop)(void *ctx);
    void *ctx;
} mf_adv_keep_ops_t;

typedef struct {
    mf_adv_keep_ops_t ops;
    uint32_t wanted_ms;                       /* what the core asked for; 0 is off */
    bool link;                                /* a relay is connected */
    bool running;                             /* the stack is advertising */
    bool retry;                               /* a start was refused for lack of room: try again */
} mf_adv_keep_t;

void mf_adv_keep_init(mf_adv_keep_t *k, const mf_adv_keep_ops_t *ops);

/* The core wants this interval (0 turns advertising off). Returns 0, or -1 when the start failed for a reason that is not "no room". */
int mf_adv_keep_want(mf_adv_keep_t *k, uint32_t interval_ms);

/* A relay connected: the stack stopped advertising by itself. */
void mf_adv_keep_connected(mf_adv_keep_t *k);

/* The link dropped. The stack still holds the connection, so nothing is started here; mf_adv_keep_recycled does it. */
void mf_adv_keep_disconnected(mf_adv_keep_t *k);

/* The stack released the connection: advertise again if the core wants it. */
void mf_adv_keep_recycled(mf_adv_keep_t *k);

/* True while a start is waiting for room: the port arms a short timer and calls mf_adv_keep_retry when it fires. */
bool mf_adv_keep_retry_pending(const mf_adv_keep_t *k);
void mf_adv_keep_retry(mf_adv_keep_t *k);

bool mf_adv_keep_running(const mf_adv_keep_t *k);

#endif
