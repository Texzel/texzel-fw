#include "mf_proto.h"

/* Omi DK2: XIAO nRF52840 Sense with the Adafruit Audio BFF (microSD, no card detect line). The card size is read when the card is
 * mounted; 32 GB is the default the Devices page shows until then. */
const mf_capability_t mf_cap_dk2 = {
    .model = "Omi DK2",
    .board = "xiao_sense",
    .storage = {.kind = MF_STORAGE_SD_CARD, .bytes = 32000000000ull, .removable = true, .card_detect = false},
    .mic = {.kind = MF_MIC_PDM, .hw_wake = false},
    .wifi = false,
    .motion = true,
    .battery_sensing = true,
    .ram_tier = MF_RAM_SMALL,
    .buttons = 1,
    .presses = MF_PRESSES_ALL,
    .outputs = MF_OUT_TONE | MF_OUT_LED,                /* the amplifier on the Audio BFF and the red LED */
    .ptt = {.gestures = MF_MEMO_GESTURE_TAP | MF_MEMO_GESTURE_PTT, .max_s = 120, .haptic = false},
};
