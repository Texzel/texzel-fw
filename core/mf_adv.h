/*
 * The advertising schedule .
 *
 * A wearable does not dial out. It advertises, and a relay that is scanning connects to it, so the battery cost of "retrying" is how
 * often it advertises. The schedule is by time since a relay last held it; speech, a button press, the charger, a full segment above
 * 80% and motion jump back to fast for a while; a pending memo overrides it with a faster schedule until a relay acknowledges it.
 * `fixtures/schedule_default.tsv` is the shared table this must match.
 */
#ifndef MF_ADV_H
#define MF_ADV_H

#include <stdbool.h>
#include <stdint.h>

#include "mf_proto.h"

typedef struct {
    uint8_t phase;                 /* mf_adv_phase_t */
    uint16_t interval_ms;          /* 0: the radio is off (the quiet part of a sleep cycle) */
} mf_adv_t;

/* A negative `since_*` means the event never happened. */
mf_adv_t mf_adv_at(const mf_policy_t *p, int64_t since_relay_s, int64_t since_reset_s, int64_t since_press_s);

const char *mf_adv_phase_name(uint8_t phase);

/* The manufacturer data of the advertisement (texzel_server/protocol/advert.py, fixtures/advert_layout.tsv): one AD structure of 7 bytes,
 * length 6, type 0xFF, company id 0xFFFF, layout version 1, the holder's place in the relay order (0xFF when nothing holds it) and the rank
 * byte (0 a memo waits, 1 context waits, 2 backlog under storage pressure, 3 backlog, 0xFF nothing waits). A level, never a count or a time. */
#define MF_ADV_MFG_LEN 7
#define MF_ADV_RANK_MEMO 0
#define MF_ADV_RANK_CONTEXT 1
#define MF_ADV_RANK_PRESSURE 2
#define MF_ADV_RANK_BACKLOG 3
#define MF_ADV_RANK_CAPTURING 4     /* a button press that is an action (a memo, an Ask) is being captured now. A relay that sees it connects at once, so the link is ready when the owner stops speaking. It outranks every other value. */
#define MF_ADV_RANK_NOTHING 0xFF

uint8_t mf_adv_rank(uint32_t memos, uint32_t context, uint32_t backlog, bool pressure);
/* `holder` below 0 is none. Writes MF_ADV_MFG_LEN bytes and returns that length. */
int mf_adv_mfg(int holder, uint32_t memos, uint32_t context, uint32_t backlog, bool pressure, uint8_t *out);

/* A recorder that holds no bond says nothing about itself. The holder and the rank bytes of an advertisement made by
 * mf_adv_mfg are set to "none" and "nothing waits", so a scanner learns neither that a memo waits nor which relay holds the recorder. The
 * layout stays version 1 and the same length. A bonded recorder sends the real bytes under a rotating private address. */
void mf_adv_mfg_hide(uint8_t *mfg);

#endif
