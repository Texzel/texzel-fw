/*
 * The cue table (docs/voice-ask-protocol.md): one table for every device.
 *
 * A cue tells the owner what the recorder is doing, with no screen. Each cue has three forms and a board plays the ones it has:
 *   buzz   the vibration motor (CV1, Clip): on and off times in ms, starting with "on".
 *   tone   the speaker (DK2): a list of beeps, a frequency in Hz (0 is a pause) and a time in ms.
 *   led    the LED, as on and off times in ms, starting with "on". Every board with an LED plays it. A board with no motor and no speaker (the DK1) shows only this.
 * A board with a motor and an LED plays both at once (the port's choice, ports/zephyr/mf_indicators.c). The plain pulses of mf_hal.h (short, double, long) stay for the
 * pairing and the boot hold; they are the Memo start, End of turn and Nothing heard cues of this table.
 *
 * Who plays what: the device plays Memo start, Ask start, End of turn, Nothing heard, Not sent. The relay asks for Processing, Done, Error and Conversation over with the
 * `cue` command ({"cmd":"cue","kind":"done"}, signed). The phone plays its own tones and buzzes as well (not this firmware's concern).
 *
 * Plain C, no platform header.
 */
#ifndef MF_CUE_H
#define MF_CUE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MF_CUE_NONE = 0,
    MF_CUE_MEMO_START,
    MF_CUE_ASK_START,
    MF_CUE_END_OF_TURN,
    MF_CUE_NOTHING_HEARD,
    MF_CUE_PROCESSING,
    MF_CUE_DONE,
    MF_CUE_ERROR,
    MF_CUE_NOT_SENT,
    MF_CUE_CONVERSATION_OVER,
    MF_CUE_COUNT
} mf_cue_t;

#define MF_CUE_MAX_STEPS 8             /* the most on and off times of a buzz or an LED form */
#define MF_CUE_MAX_TONES 5

typedef struct {
    uint16_t hz;                       /* 0 is a pause */
    uint16_t ms;
} mf_cue_tone_t;

typedef struct {
    const char *name;                  /* the wire name of a cue the relay may ask for, or of a start cue in the buttons policy; "" for the others */
    uint16_t buzz[MF_CUE_MAX_STEPS];
    uint8_t nbuzz;
    uint16_t led[MF_CUE_MAX_STEPS];
    uint8_t nled;
    mf_cue_tone_t tone[MF_CUE_MAX_TONES];
    uint8_t ntone;
} mf_cue_def_t;

/* The definition of a cue (NULL for MF_CUE_NONE or a value out of range). */
const mf_cue_def_t *mf_cue_def(mf_cue_t kind);

/* How long the cue is audible or felt, in ms: the longer of its buzz and its tone. A recording that is open while it plays carries the span as a cue mark. */
uint32_t mf_cue_total_ms(mf_cue_t kind, bool buzz, bool tone);

/* The wire names. "ask" and "memo" are the start cues of the buttons policy, "none" is MF_CUE_NONE there. The relay's `cue` command takes "processing", "done", "error" and
 * "conversation_over". mf_cue_from_name finds any of the names above; false for another. */
const char *mf_cue_name(mf_cue_t kind);
bool mf_cue_from_name(const char *name, mf_cue_t *out);
bool mf_cue_relay_may_ask(mf_cue_t kind);

#endif /* MF_CUE_H */
