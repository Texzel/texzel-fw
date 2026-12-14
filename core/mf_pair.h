/*
 * Pairing by physical presence.
 *
 * The recorder has one button and no screen. A stranger in radio range must not be able to pair with it, so a new pairing needs the owner's
 * hands twice, and the first needs a quiet recorder:
 *
 *   hold 5 s, while nothing is recording    the pairing window opens for 60 s (two short pulses)
 *   a phone asks to pair (inside the window)  the phone shows a code; the recorder waits up to 30 s for one press (a short pulse every
 *                                            1.5 s); the press accepts
 *   keep holding to 10 s                     every bond is forgotten (one long pulse) and the window closes
 *
 * A pairing request outside the window is refused by the port. One pairing closes the window.
 *
 * How the gestures stay apart from the others (tests/test_pair.c):
 *   - The hold counts only when the button goes down while no capture, no meeting and no ambient segment is open. A press that ends a
 *     memo, or the 3 s hold that stops a commanded capture (MF_LONG_PRESS_MS), never counts, whatever its length.
 *   - A commanded capture that starts during the hold cancels it.
 *   - The 2 s hold at boot (the logging mode, app/src/mf_app.c boot_gesture) waits for the button to go up before the loop starts, so
 *     the hold has no press edge here and cannot count.
 *   - The first press of a hold starts a memo capture like any press (so no speech is lost). When the 5 s mark is reached the capture is
 *     dropped (MF_PAIR_EV_DROP_CAPTURE) and the button is hidden from the recorder until it is released, so the rest of the hold and the
 *     release leave no memo behind.
 *   - A press that accepts a pairing is the owner's answer and is hidden from the recorder the same way.
 *
 * Plain C, no platform header, one thread (the application loop). The port is told the window (mf_ble_t.pair_window) and answers the
 * request itself from that flag, so the Bluetooth thread never touches this structure.
 */
#ifndef MF_PAIR_H
#define MF_PAIR_H

#include <stdbool.h>
#include <stdint.h>

#define MF_PAIR_HOLD_OPEN_MS 5000u        /* hold this long, idle, to open the window */
#define MF_PAIR_HOLD_UNPAIR_MS 10000u     /* keep holding to this to forget every bond */
#define MF_PAIR_WINDOW_MS 60000u          /* how long the window stays open */
#define MF_PAIR_CONFIRM_MS 30000u         /* how long the recorder waits for the accepting press once a phone asked */
#define MF_PAIR_REMIND_MS 1500u           /* a short pulse this often while it waits for the press */

#define MF_PAIR_EV_OPENED 0x01u           /* the 5 s hold is done and the window is open: two short pulses */
#define MF_PAIR_EV_CLOSED 0x02u           /* the window is closed now (timeout, pairing over, or unpair) */
#define MF_PAIR_EV_ACCEPT 0x04u           /* the owner pressed: tell the port to confirm the code */
#define MF_PAIR_EV_REJECT 0x08u           /* nobody pressed in time: tell the port to cancel the pairing */
#define MF_PAIR_EV_UNPAIR 0x10u           /* the 10 s hold: forget every bond */
#define MF_PAIR_EV_TIMEOUT 0x20u          /* a window or a wait for the press ran out with no pairing: one long pulse */
#define MF_PAIR_EV_REMIND 0x40u           /* a pairing waits for the press: one short pulse */
#define MF_PAIR_EV_DROP_CAPTURE 0x80u     /* the hold fired: drop the memo capture the first press started */

typedef enum {
    MF_PAIR_CLOSED = 0,
    MF_PAIR_OPEN,                         /* new pairings are allowed */
    MF_PAIR_CONFIRM,                      /* a phone asked and the code waits for the owner's press */
} mf_pair_state_t;

typedef struct {
    mf_pair_state_t state;
    uint64_t deadline_ms;                 /* end of the window, or of the wait for the press */
    uint64_t remind_ms;                   /* next short pulse while waiting */
    uint64_t down_ms;                     /* when the current press began */
    bool prev_down;
    bool armed;                           /* the current press began idle: it may become a pairing hold */
    bool open_fired, unpair_fired;
    bool accepted;                        /* the press has been taken; the pairing completes (or fails) in the port */
    bool mask;                            /* the button belongs to this module until it is released */
} mf_pair_t;

/* `button_down`: the button is down now. A press already under way at the start (a jammed button, the boot hold) has no edge to count from, so it
 * can never become a pairing hold. */
void mf_pair_init(mf_pair_t *p, bool button_down);

/* One look at the button. `recording`: a capture, a meeting or an ambient segment is open (only read on the press edge). `meeting`: a
 * commanded capture is running (read all through the hold). Returns MF_PAIR_EV_* bits. */
uint32_t mf_pair_frame(mf_pair_t *p, bool button_down, bool recording, bool meeting, uint64_t now_ms);

/* The port reports a phone that asks to pair and waits for the owner. True when the window is open and the wait starts; false when the
 * port must cancel the pairing. */
bool mf_pair_request(mf_pair_t *p, uint64_t now_ms);

/* The pairing ended, well or not: the window closes. Returns MF_PAIR_EV_CLOSED, or 0 when it was closed already. */
uint32_t mf_pair_done(mf_pair_t *p);

/* May a phone start a new pairing now? */
bool mf_pair_window_open(const mf_pair_t *p);

/* What the recorder (mf_rec_frame) is to see of the button: down only while the press is the recorder's own. */
bool mf_pair_button(const mf_pair_t *p, bool button_down);

/* Milliseconds from `now_ms` to the next thing this module has to do, UINT32_MAX when it waits for the button alone. */
uint32_t mf_pair_next_ms(const mf_pair_t *p, uint64_t now_ms);

#endif
