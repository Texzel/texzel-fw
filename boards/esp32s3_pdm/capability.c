#include "mf_proto.h"

/* Generic ESP32-S3 (DevKitM-1) with a PDM MEMS microphone and a microSD module: no battery sensing, no card detect line, one button. */
const mf_capability_t mf_cap_esp32s3_pdm = {
    .model = "ESP32-S3 DevKitM-1 PDM",
    .board = "esp32s3_pdm",
    .storage = {.kind = MF_STORAGE_SD_CARD, .bytes = 32000000000ull, .removable = true, .card_detect = false},
    .mic = {.kind = MF_MIC_PDM, .hw_wake = false},
    .wifi = true,
    .motion = false,
    .battery_sensing = false,
    .ram_tier = MF_RAM_LARGE,
    .buttons = 1,
    .presses = MF_PRESSES_ALL,                           /* no LED, motor or speaker is wired: the owner gets no cue on this board */
    .ptt = {.gestures = MF_MEMO_GESTURE_TAP | MF_MEMO_GESTURE_PTT, .max_s = 120, .haptic = false},
};
