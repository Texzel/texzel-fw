#include "mf_proto.h"

/* Omi CV1: nRF5340 with 512 MB of soldered SD NAND (about 33 hours, the known limit) and a T5838 microphone that wakes the chip on sound. */
const mf_capability_t mf_cap_cv1 = {
    .model = "Omi CV1",
    .board = "omi_cv1",
    .storage = {.kind = MF_STORAGE_SD_NAND, .bytes = 512000000ull, .removable = false, .card_detect = false},
    .mic = {.kind = MF_MIC_T5838, .hw_wake = true},
    .wifi = true,
    .motion = true,
    .battery_sensing = true,
    .ram_tier = MF_RAM_MEDIUM,
    .buttons = 1,
    .presses = MF_PRESSES_ALL,
    .outputs = MF_OUT_HAPTIC,                            /* the vibration motor on P0.25; no LED */
    .ptt = {.gestures = MF_MEMO_GESTURE_TAP | MF_MEMO_GESTURE_PTT, .max_s = 120, .haptic = true},
};
