/*
 * When the device may power off .
 *
 * Powering off arms the button as the wake source and stops the processor. If the owner still holds the button (they pressed it to power
 * the device off, or a relay asked for it and the button happens to be down), the wake is already true: the device starts again at once. So
 * the device waits for the button to be released first, for long enough to ignore contact bounce, and only then arms the wake. The port looks
 * at the button once more with interrupts locked just before it arms (mf_power_t.power_off); when the button went down in between, the
 * caller starts waiting again.
 *
 * A button that never comes up (jammed, or held in a pocket) must not stop the power off for ever: after MF_PO_JAMMED_MS the wake is armed
 * on the release instead, so the device sleeps and wakes when the button is let go.
 *
 * Plain C, no platform header. The caller polls it from its own loop (the application loop feeds the watchdog).
 */
#ifndef MF_POWEROFF_H
#define MF_POWEROFF_H

#include <stdbool.h>
#include <stdint.h>

#define MF_PO_RELEASE_MS 50           /* the button must stay up this long: contact bounce */
#define MF_PO_JAMMED_MS 10000         /* held for this long from the start: stop waiting for it */

typedef enum {
    MF_PO_WAIT = 0,                   /* the button is down, or has not been up long enough */
    MF_PO_ARM_ON_PRESS,               /* the button is up: arm the wake on a press and power off */
    MF_PO_ARM_ON_RELEASE,             /* the button is jammed down: arm the wake on its release and power off */
} mf_po_action_t;

typedef struct {
    uint64_t started_ms;
    uint64_t up_since_ms;
    bool up;
} mf_poweroff_t;

void mf_poweroff_start(mf_poweroff_t *p, uint64_t now_ms);

/* What to do now, given the button as it reads now. */
mf_po_action_t mf_poweroff_poll(mf_poweroff_t *p, bool button_down, uint64_t now_ms);

/* The port refused to arm (-EAGAIN): the button was not as it read. Wait again; the time already waited counts towards MF_PO_JAMMED_MS. */
void mf_poweroff_again(mf_poweroff_t *p);

#endif
