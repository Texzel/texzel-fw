/*
 * The six interfaces the portable core talks to, and a seventh, optional one for
 * what must survive a reboot.
 *
 * core/ never includes a platform header. Everything it needs from the world comes through these tables, which a port fills in:
 *   ports/zephyr/   every Nordic board, and the ESP32 S3 on upstream Zephyr
 *   ports/esp-idf/  only if Zephyr's Bluetooth proves weak on the ESP32 S3
 * The host tests fill them with a fake clock, a simulated card and recorded audio.
 *
 * Every function takes the table's own `ctx` first. Functions return 0 or a positive count on success and a negative errno on failure.
 */
#ifndef MF_HAL_H
#define MF_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mf_crypto.h"

/* 1. Block storage. Sectors are 512 bytes. */
#define MF_SECTOR 512u

typedef struct mf_storage {
    void *ctx;
    uint64_t (*sector_count)(void *ctx);
    int (*read)(void *ctx, uint64_t sector, void *buf, uint32_t sectors);
    int (*write)(void *ctx, uint64_t sector, const void *buf, uint32_t sectors);
    int (*sync)(void *ctx);                /* every write before this call is durable when it returns 0 */
    int (*present)(void *ctx);             /* optional (NULL when the board has no card detect): 1 present, 0 absent */
    /* Optional (NULL when the card's supply cannot be switched). power(false) cuts the card's supply: the core calls it only with nothing
     * open and everything synced. The next read, write, sync or sector_count powers the card up again and starts it from cold, the port
     * does that itself, so the core never has to remember to wake it. power(true) wakes it on purpose. Both are safe to repeat. */
    int (*power)(void *ctx, bool on);
} mf_storage_t;

/* 2. Audio source: 16 kHz mono 16 bit PCM, in frames of 20 ms (320 samples). */
#define MF_FRAME_SAMPLES 320u

/* What the audio path lost between the microphone and the application, counted by the port (core/mf_gap.h): DMA or PDM buffer overruns,
 * blocks the driver delivered late or not at all, and blocks the port had to drop. Totals since the port started, over every time the
 * microphone ran (the time it was off is not a gap). Read them with the microphone stopped. */
typedef struct mf_audio_gaps {
    uint32_t blocks;                 /* 20 ms blocks the driver delivered */
    uint32_t lost_samples;           /* 16 kHz samples that never reached the application */
    uint32_t gaps;                   /* how many separate gaps those samples were lost in */
    uint32_t longest_gap_samples;    /* the longest of them */
} mf_audio_gaps_t;

typedef struct mf_audio {
    void *ctx;
    int (*read_frame)(void *ctx, int16_t *pcm);  /* 1 when a frame was delivered, 0 when none is ready */
    int (*power)(void *ctx, bool on);            /* mic clock and amplifier; optional */
    void (*gaps)(void *ctx, mf_audio_gaps_t *out); /* samples lost so far; optional (NULL: this port does not count them) */
    /* The microphone's own sleep (core/mf_micsleep.h). All three are optional together (NULL: the board's microphone cannot wake the chip, or the image was
     * built without CONFIG_MF_MIC_SLEEP). Called from the application loop, one at a time.
     *   sleep_enter  stop the microphone, keep its supply, arm its acoustic wake at `level` (0 to 15, 60 dB SPL plus 2.5 dB a step). 0 or a negative errno;
     *                on an error the port has put the microphone back to running if it could, and the next sleep_exit finishes the job.
     *   sleep_exit   start the microphone again from the sleep (the supply never went off, so no settle time). Safe to repeat and safe when it is running.
     *   sleep_wake   bit 0: the wake pin rose since sleep_enter (cleared by this call); bit 1: it is high now. -ENODEV when the microphone is not asleep. */
    int (*sleep_enter)(void *ctx, uint8_t level);
    int (*sleep_exit)(void *ctx);
    int (*sleep_wake)(void *ctx);
} mf_audio_t;

/* 3. Bluetooth peripheral. The advertising schedule is the core's; the port only applies one interval at a time. */
typedef struct mf_ble {
    void *ctx;
    int (*advertise)(void *ctx, uint32_t interval_ms); /* 0 turns the radio off */
    int (*notify)(void *ctx, const uint8_t *msg, size_t len);       /* one JSON message on the events characteristic, split by the port */
    int (*notify_data)(void *ctx, const uint8_t *frame, size_t len); /* one chunk frame (core/mf_xfer.h) on the data characteristic, whole;
                                                                         -ENOMEM or -EAGAIN when the link has no room: try again later */
    size_t (*data_max)(void *ctx);                                   /* the largest frame notify_data can carry on this link (ATT MTU minus 3) */
    bool (*connected)(void *ctx);
    /* Optional (NULL: this port advertises no manufacturer data). The AD structure of core/mf_adv.h (MF_ADV_MFG_LEN bytes) to put in the
     * advertising data; called when the bytes change, and the port applies them at once if it is advertising. */
    int (*set_mfg)(void *ctx, const uint8_t *ad, size_t len);

    /* Pairing (core/mf_pair.h). All four are optional together (NULL: this port keeps no bonds and takes no pairing, as the
     * simulator's early stand in did); a port that has them refuses every pairing outside the window.
     *   pair_window  the core's window is open (true) or closed. The port allows a new pairing only while it is open.
     *   pair_decide  the owner's answer to the code a phone asked to confirm: true accepts it, false cancels the pairing.
     *   unpair_all   forget every bond and drop the link. 0 or a negative errno.
     *   bonded       at least one bond is stored. */
    void (*pair_window)(void *ctx, bool open);
    void (*pair_decide)(void *ctx, bool accept);
    int (*unpair_all)(void *ctx);
    bool (*bonded)(void *ctx);
} mf_ble_t;

/* 4. Timers and clock. */
typedef struct mf_clock {
    void *ctx;
    uint64_t (*mono_ms)(void *ctx);               /* since boot, never goes back */
} mf_clock_t;

/* 5. Power and battery. */
typedef struct mf_power {
    void *ctx;
    int (*battery_pct)(void *ctx);                /* 0 to 100, or -1 if the board cannot sense it */
    bool (*charging)(void *ctx);
    /* Optional (NULL: the board cannot power itself off, or this build has no power off). The last step of a power off (core/mf_poweroff.h
     * says when to take it): arm the button as the wake source and enter the board's off state. The port looks at the button once more
     * with interrupts locked, right before it arms the wake: a held button is what wakes the device straight back up. With
     * wake_on_release false the wake is a press and the button must be up; with true (a jammed button) the wake is a release and the button
     * must be down. When the button is not as the caller assumed the port arms nothing and returns -EAGAIN. On a board a success does not
     * return. A stand in returns 0. */
    int (*power_off)(void *ctx, bool wake_on_release);
} mf_power_t;

/* 6. Indicators and inputs: LED, haptic, button, motion. */
typedef enum { MF_PULSE_SHORT, MF_PULSE_DOUBLE, MF_PULSE_LONG } mf_pulse_t;

typedef struct mf_indicators {
    void *ctx;
    void (*pulse)(void *ctx, mf_pulse_t kind);    /* LED, plus haptic where the board has one */
    bool (*button_down)(void *ctx);
    bool (*motion)(void *ctx);                    /* true once since the last call; NULL on boards without a sensor */
    /* Optional (NULL: the recorder maps each cue to the nearest pulse above). Play a cue of core/mf_cue.h (`kind` is an mf_cue_t): the buzz on a board with a motor, the tone on a
     * board with a speaker, the LED where there is one, as the table row says. Never blocks. A cue that is still playing is replaced by the new one. */
    void (*cue)(void *ctx, uint8_t kind);
} mf_indicators_t;

/* 7. Persistent settings, optional (the other six are required): one small blob that survives a reboot, the recording rules the relay
 * last sent (core/mf_settings.h). A write that is cut by a power loss must leave the old blob readable. A port without one leaves the
 * table zeroed and the device starts from its defaults at every boot. */
typedef struct mf_kv {
    void *ctx;
    int (*read)(void *ctx, uint8_t *buf, size_t cap);          /* the length stored, or -ENOENT when nothing is stored */
    int (*write)(void *ctx, const uint8_t *buf, size_t len);
    int (*erase)(void *ctx);                                   /* factory reset */
} mf_kv_t;

/* 9. Update doors, optional (core/mf_update.h): all functions NULL and both flags false when the port has none, and the recorder answers
 * every update_mode command with "unsupported". The images are always checked by the bootloader, never by this table. */
typedef struct mf_update_io {
    void *ctx;
    bool usb_supported;                           /* the image has the SMP service over USB CDC, and the port can open and close its window */
    bool ble_supported;                           /* the image has the SMP service, and the port can show or hide it */
    bool (*usb_present)(void *ctx);               /* the cable is in (VBUS) */
    /* Open (true) or close (false) the SMP service on the USB CDC port. Closed is the state at boot: every request is refused. */
    void (*usb_window)(void *ctx, bool open);
    /* Show (true) or hide (false) the SMP service on the Bluetooth link. Hidden is the state at boot. */
    void (*ble_window)(void *ctx, bool open);
    /* The copy guard (core/mf_update.h): true when the bootloader of this image overwrites the old image (Standard CV1 and Clip). The application then refuses
     * the update_mode command unless the cable is in and the cell is high enough, and the port refuses the SMP commands that start the copy (image state set and
     * reset) the same way. `copy_allowed` hands the port the application's verdict on the cell (the port reads the cable itself, at the moment of the command). */
    bool copy_guard;
    void (*copy_allowed)(void *ctx, bool battery_ok);
    /* docs/ota-ble.md: the version floor for the upload check. The application hands it to the port at start and each time the floor rises: the newest version this
     * recorder has kept, or MF_UPDATE_MIN_VERSION when none. The port refuses an upload whose first chunk is older (core/mf_update.h, mf_update_image_check). Optional. */
    void (*set_floor)(void *ctx, const char *floor);
    /* The in app update gate (docs/ota-ble.md): the SHA-256 (32 bytes) of the image that a signed update_mode command approved, or NULL when the approval ends (the window
     * closed). The port refuses the SMP commands that start the copy (`image test`, `image confirm`) unless the second slot holds exactly that image. Optional. */
    void (*set_approved)(void *ctx, const uint8_t *sha256);
    /* The SHA-256 (32 bytes) of the image that runs, in the form the signed update_mode command carries it (header to the end of the TLV area), worked out once by the port at
     * start. NULL when the board has no such image (a board with no MCUboot header in its slot). The capability record reports it as image_sha256. */
    const uint8_t *running_sha256;
} mf_update_io_t;

/* 10. The update record, optional (core/mf_floor.h): a small blob that survives an image copy and holds the version floor. Empty (NULL functions) when the port has none.
 * There is no trial boot and no confirm: the bootloaders that the boards ship with swap nothing and revert nothing. */
typedef struct mf_boot_io {
    void *ctx;
    mf_kv_t kv;
} mf_boot_io_t;

/* 11. Watchdog, optional (core/mf_watchdog.h): `supported` false and every function NULL when the image has no hardware watchdog (a build with CONFIG_MF_WATCHDOG
 * off, a bench build MF_DEV=1, a board with no watchdog node). The application then supervises nothing and reports no reset cause. */
/* MF_RESET_WAKE (a wake from the board's off state) and MF_RESET_LOCKUP (the core locked up) are the two that the safe mode rules (core/mf_safe.h) need apart from the rest. The
 * capability record still says "other" for both (core/mf_watchdog.c), so the wire is the same as before. */
typedef enum { MF_RESET_NONE = 0, MF_RESET_POWER, MF_RESET_PIN, MF_RESET_SOFTWARE, MF_RESET_WATCHDOG, MF_RESET_BROWNOUT, MF_RESET_OTHER, MF_RESET_WAKE, MF_RESET_LOCKUP } mf_reset_t;

typedef struct mf_wdt {
    void *ctx;
    bool supported;
    /* Start the hardware watchdog: it resets the chip when `feed` has not been called for `timeout_ms`. It runs in sleep, stops only in System OFF, and is paused
     * while a debugger halts the core. 0, or a negative errno (the image then runs with no watchdog and says so in the log). */
    int (*start)(void *ctx, uint32_t timeout_ms);
    void (*feed)(void *ctx);
    /* Why the chip started, read once and then cleared in the chip (the cause bits of the nRF are sticky). MF_RESET_NONE when the chip does not say. */
    mf_reset_t (*cause)(void *ctx);
    /* MF_WD_RET_LEN bytes of RAM that survive a reset and are not cleared at start (a noinit variable), or NULL when the port has none. */
    uint8_t *(*retained)(void *ctx);
    /* Safe mode (core/mf_safe.h): MF_CRASH_RET_LEN bytes of RAM that survive a reset, like `retained`, for the crash note and the count of failed starts. NULL when the port has none:
     * the recorder then never counts a crash and never starts in safe mode. */
    uint8_t *(*retained_crash)(void *ctx);
    /* Restart the chip now (a cold reset). Optional. Used only to try a full start again after a safe or degraded start. A stand in records the call. */
    void (*restart)(void *ctx);
} mf_wdt_t;

typedef struct mf_hal {
    mf_storage_t storage;
    mf_audio_t audio;
    mf_ble_t ble;
    mf_clock_t clock;
    mf_power_t power;
    mf_indicators_t ind;
    mf_kv_t kv;
    mf_crypto_t crypto;            /* 8. optional (hal/mf_crypto.h): all functions NULL when the port has none, and the recorder seals nothing */
    mf_kv_t seckv;                 /* the keys and the replay counters (core/mf_sec.h): the same shape as kv, another blob; empty when the port has none */
    mf_update_io_t update;         /* 9. optional: the USB and Bluetooth update doors */
    mf_boot_io_t boot;             /* 10. optional: the trial boot's confirm and reset, and the record of how it went */
    mf_wdt_t wdt;                  /* 11. optional: the hardware watchdog */
} mf_hal_t;

#endif /* MF_HAL_H */
