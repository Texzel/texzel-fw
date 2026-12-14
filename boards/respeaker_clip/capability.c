#include "mf_proto.h"

/* Seeed reSpeaker Clip. Recording goes to the microSD card (FAT in Seeed's firmware, our ring on the raw card), on SPI4 as the SDHC-SPI
 * disk "SD" (Seeed's README: "microSD (FAT) + 64 Mbit external SPI flash (LittleFS)"). The slot is inside the sealed case, so the card
 * is not user removable in normal use. The retail unit ships with a 2 GB card (Seeed lists "2 GB internal storage, about 140 h"), which
 * is the nominal size below; the application replaces it with the size read from the card once it is mounted (app/src/mf_app.c), so no
 * capability claims a size the card does not have. The card has no detect line (Seeed's devicetree has no cd-gpios), so a missing card is
 * found the way the port finds any failed access: the mount fails and core reports "no card".
 *
 * The 8 MB SPI flash (PY25Q64H: OTA slots and about 6.8 MB of LittleFS) holds Seeed's settings and serial number. This capability
 * describes the recording storage only, so the flash has no entry here (the struct has one storage slot); the port never writes to it.
 *
 * USB mass storage: Seeed's firmware can hand the card to a host over USB (AT+USB=on) and unmounts it from the application meanwhile.
 * Our images do not enable USB MSC. The rule: never plug a Clip into a computer with the factory firmware's MSC on while
 * our firmware is recording or has the ring open, since two writers on one raw card corrupt it.
 * Storage size, microphone and buttons are confirmed when the hardware arrives. */
const mf_capability_t mf_cap_clip = {
    .model = "reSpeaker Clip",
    .board = "respeaker_clip",
    .storage = {.kind = MF_STORAGE_SD_CARD, .bytes = 2000000000ull, .removable = false, .card_detect = false},
    .mic = {.kind = MF_MIC_PDM, .hw_wake = false},
    .wifi = true,
    .motion = false,                 /* no IMU node in Seeed's board file and no driver: true when one exists */
    .battery_sensing = true,
    .ram_tier = MF_RAM_MEDIUM,
    .buttons = 1,                    /* one button is wired in this firmware (P1.15) */
    .presses = MF_PRESSES_ALL,
    .outputs = MF_OUT_HAPTIC,        /* the vibration motor on the PMIC (boards/respeaker_clip/mf.overlay); no LED */
    .ptt = {.gestures = MF_MEMO_GESTURE_TAP | MF_MEMO_GESTURE_PTT, .max_s = 120, .haptic = true},
};
