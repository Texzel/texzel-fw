#include "mf_cue.h"

#include <string.h>

/* The table of cues (docs/voice-ask-protocol.md). The buzz of Memo start, End of turn and Nothing heard are today's short, double and long pulses of ports/zephyr/mf_indicators.c
 * (80 ms, 80 80 80, 600 ms), so a board that plays only pulses keeps its feel. */
static const mf_cue_def_t DEFS[MF_CUE_COUNT] = {
    [MF_CUE_NONE] = {.name = "none"},
    [MF_CUE_MEMO_START] = {.name = "memo", .buzz = {80}, .nbuzz = 1, .led = {80}, .nled = 1, .tone = {{880, 80}}, .ntone = 1},
    [MF_CUE_ASK_START] = {.name = "ask", .buzz = {80, 80, 250}, .nbuzz = 3, .led = {80, 80, 80}, .nled = 3, .tone = {{660, 100}, {0, 50}, {990, 100}}, .ntone = 3},
    [MF_CUE_END_OF_TURN] = {.name = "end_of_turn", .buzz = {80, 80, 80}, .nbuzz = 3, .led = {80, 80, 80}, .nled = 3, .tone = {{990, 100}, {0, 50}, {660, 100}}, .ntone = 3},
    [MF_CUE_NOTHING_HEARD] = {.name = "nothing_heard", .buzz = {600}, .nbuzz = 1, .led = {600}, .nled = 1, .tone = {{330, 400}}, .ntone = 1},
    /* Processing has no buzz and no tone: the LED breathes three times (the relay asks again if the answer takes longer) */
    [MF_CUE_PROCESSING] = {.name = "processing", .led = {300, 700, 300, 700, 300, 700}, .nled = 6},
    [MF_CUE_DONE] = {.name = "done", .buzz = {80}, .nbuzz = 1, .led = {80}, .nled = 1, .tone = {{1320, 80}}, .ntone = 1},
    [MF_CUE_ERROR] = {.name = "error", .buzz = {80, 80, 80, 80, 80}, .nbuzz = 5, .led = {60, 60, 60, 60, 60}, .nled = 5, .tone = {{330, 100}, {0, 60}, {330, 100}, {0, 60}, {330, 100}}, .ntone = 5},
    [MF_CUE_NOT_SENT] = {.name = "not_sent", .buzz = {250, 250, 250}, .nbuzz = 3, .led = {250, 250, 250, 250, 250}, .nled = 5, .tone = {{330, 500}}, .ntone = 1},
    [MF_CUE_CONVERSATION_OVER] = {.name = "conversation_over", .buzz = {250, 120, 80}, .nbuzz = 3, .led = {600}, .nled = 1, .tone = {{990, 100}, {0, 50}, {770, 100}, {0, 50}, {550, 100}}, .ntone = 5},
};

const mf_cue_def_t *mf_cue_def(mf_cue_t kind)
{
    return kind > MF_CUE_NONE && kind < MF_CUE_COUNT ? &DEFS[kind] : NULL;
}

static uint32_t sum(const uint16_t *v, uint8_t n)
{
    uint32_t t = 0;

    for (uint8_t i = 0; i < n; i++) {
        t += v[i];
    }
    return t;
}

uint32_t mf_cue_total_ms(mf_cue_t kind, bool buzz, bool tone)
{
    const mf_cue_def_t *d = mf_cue_def(kind);
    uint32_t b = 0, t = 0;

    if (!d) {
        return 0;
    }
    if (buzz) {
        b = sum(d->buzz, d->nbuzz);
    }
    if (tone) {
        for (uint8_t i = 0; i < d->ntone; i++) {
            t += d->tone[i].ms;
        }
    }
    return b > t ? b : t;
}

const char *mf_cue_name(mf_cue_t kind)
{
    return kind < MF_CUE_COUNT ? DEFS[kind].name : "";
}

bool mf_cue_from_name(const char *name, mf_cue_t *out)
{
    for (int k = 0; k < MF_CUE_COUNT; k++) {
        if (strcmp(DEFS[k].name, name) == 0) {
            *out = (mf_cue_t)k;
            return true;
        }
    }
    return false;
}

bool mf_cue_relay_may_ask(mf_cue_t kind)
{
    return kind == MF_CUE_PROCESSING || kind == MF_CUE_DONE || kind == MF_CUE_ERROR || kind == MF_CUE_CONVERSATION_OVER;
}
