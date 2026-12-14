#include "mf_proto.h"

/* Omi DK1: the same XIAO nRF52840 Sense with no card, or an add on. Without a card it keeps about 2 MB of flash, so its storage full
 * warning comes at once and nothing can wait for a relay for long. */
const mf_capability_t mf_cap_dk1 = {
    .model = "Omi DK1",
    .board = "xiao_sense",
    .storage = {.kind = MF_STORAGE_FLASH, .bytes = 2000000ull, .removable = false, .card_detect = false},
    .mic = {.kind = MF_MIC_PDM, .hw_wake = false},
    .wifi = false,
    .motion = true,
    .battery_sensing = true,
    .ram_tier = MF_RAM_SMALL,
    .buttons = 1,
    .presses = MF_PRESSES_ALL,
    .outputs = MF_OUT_LED,                               /* the red LED; no amplifier */
    .ptt = {.gestures = MF_MEMO_GESTURE_TAP | MF_MEMO_GESTURE_PTT, .max_s = 120, .haptic = false},
};
