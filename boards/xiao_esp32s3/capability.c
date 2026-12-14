#include "mf_proto.h"

/* Seeed XIAO ESP32S3 Sense: PDM microphone and a microSD slot on the Sense board; Wi-Fi and Bluetooth LE on one chip. The values match the
 * shared fixture capability_xiao_esp32s3.json. The board has no card detect line and no battery divider that Zephyr knows of, so both are false
 * (fixed with the fixture; if a later wiring adds either, change the fixture in texzel-server first). */
const mf_capability_t mf_cap_xiao_esp32s3 = {
    .model = "XIAO ESP32S3 Sense",
    .board = "xiao_esp32s3",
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
