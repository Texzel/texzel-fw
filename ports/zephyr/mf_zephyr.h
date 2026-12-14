/*
 * The Zephyr port: the six interfaces of hal/mf_hal.h, one backend per interface, chosen by Kconfig (ports/zephyr/Kconfig).
 *
 *   real boards   disk_access (microSD or SD NAND), the DMIC API, GATT, gpio and adc, the kernel clock
 *   native_sim    a file backed card, audio read from a recorded file (or generated), and a Bluetooth stand in held in memory
 *
 * Everything board specific is read from devicetree (`/zephyr,user` properties, see ports/zephyr/README.md), so the port holds no pin
 * and no board name. The application (app/) owns the session logic; the port only moves bytes.
 */
#ifndef MF_ZEPHYR_H
#define MF_ZEPHYR_H

#include <errno.h>

#include <zephyr/sys/util.h>

#include "mf_cue.h"
#include "mf_hal.h"

/* Each returns 0 or a negative errno. A backend that is not configured is not linked. */
int mf_port_storage_init(mf_storage_t *s);
int mf_port_audio_init(mf_audio_t *a);
int mf_port_ble_init(mf_ble_t *b);
void mf_port_clock_init(mf_clock_t *c);
void mf_port_power_init(mf_power_t *p);
/* mf_power_t.power_off of a board (mf_indicators.c, which owns the button). Built only with CONFIG_POWEROFF and a button. */
int mf_port_power_off(void *ctx, bool wake_on_release);
/* Tells the battery model whether the wearable is busy (a segment open, a relay connected, or charging). The current sensor is one reading of a
 * processor that is awake: while idle the model is fed the known average instead. A board without a model ignores it. */
void mf_port_power_set_active(bool active);
void mf_port_indicators_init(mf_indicators_t *i);

/* the cue tones of a board with a speaker (mf_tone_i2s.c, CONFIG_MF_CUE_TONE). mf_port_tone_play queues the tone of a cue and never blocks; false when the board has none. */
#ifdef CONFIG_MF_CUE_TONE
int mf_port_tone_init(void);
bool mf_port_tone_play(mf_cue_t kind);
#else
static inline int mf_port_tone_init(void) { return -ENOTSUP; }
static inline bool mf_port_tone_play(mf_cue_t kind) { (void)kind; return false; }
#endif

/* The optional seventh (CONFIG_MF_SETTINGS): the recording rules kept across a reboot. */
int mf_port_kv_init(mf_kv_t *kv);

/* The eighth (CONFIG_MF_SEAL): PSA Crypto behind hal/mf_crypto.h, and a second blob in the settings for the keys and the replay counters (core/mf_sec.h). */
int mf_port_crypto_init(mf_crypto_t *c);
int mf_port_seckv_init(mf_kv_t *kv);

/* The ninth, always called: fills the update doors this image has (CONFIG_MF_UPDATE_BLE) and leaves the rest empty. On the
 * Bluetooth side it hides the SMP service. native_sim has a stand in (ports/zephyr/sim/mf_sim_board.c). */
void mf_port_update_init(mf_update_io_t *u);

/* The tenth, always called: the settings blob "texzel/boot" that holds the update record and the version floor (core/mf_floor.h). native_sim uses the same code. */
void mf_port_boot_init(mf_boot_io_t *b);
int mf_port_bootkv_init(mf_kv_t *kv);

/* The eleventh, always called: the hardware watchdog, the reset cause and the 8 retained bytes (mf_wdt.c; native_sim has a stand in). With CONFIG_MF_WATCHDOG off the
 * table has no `start`, but it still says why the chip started. A board with no watchdog node leaves it empty. */
void mf_port_wdt_init(mf_wdt_t *w);
/* The microphone reader thread's side of the supervisor (core/mf_watchdog.h, MF_WD_AUDIO): expect(true) when the microphone starts and expect(false) when it stops,
 * alive() on every pass of the reader. The supervisor asks audio(): true when the reader is expected, and `seen_ms` is the (low 32 bits of the) clock at its last pass. */
void mf_port_wd_audio_expect(bool on);
void mf_port_wd_audio_alive(void);
bool mf_port_wd_audio(uint32_t *seen_ms);

/* The cable path of enrollment (CONFIG_MF_ENROLL_SERIAL, a build with the serial console): the callback gets each line that asks for enrollment, from a
 * thread of the port, and the application loop answers through mf_port_enroll_reply. Other builds have neither function. */
typedef void (*mf_port_enroll_cb_t)(const char *line, size_t len, void *ctx);
void mf_port_enroll_set_handler(mf_port_enroll_cb_t cb, void *ctx);
void mf_port_enroll_reply(const char *text, size_t len);

/* Fills all six, and the seventh when the image has it (a failure there leaves it empty and is not fatal: the device starts from its
 * defaults). Stops at the first of the six that fails and returns its error. */
int mf_port_hal_init(mf_hal_t *hal);

/* docs/safe-mode.md: the same, in steps, so that the application starts Bluetooth first and goes on when the card or the microphone does not start. `early` clears the table and
 * fills the interfaces that cannot fail (clock, power, indicators, the update doors, the update record, the watchdog). The application then calls mf_port_ble_init, mf_port_storage_init and
 * mf_port_audio_init itself, puts the stand ins below in the place of a part that failed or was left out on purpose, and ends with `kv` (the optional seventh and eighth). */
void mf_port_hal_init_early(mf_hal_t *hal);
void mf_port_hal_init_kv(mf_hal_t *hal);
/* A card that is not there (present() says 0, every access -ENODEV) and a microphone that delivers nothing. */
void mf_port_storage_stub(mf_storage_t *s);
void mf_port_audio_stub(mf_audio_t *a);

/* The crash note (core/mf_safe.h). The image id comes first, before anything can fault: the note is written under it. mf_port_crash_fault is what the fatal error handler does before it
 * restarts the chip: it announces a fault in the note (`pc` is the address, 0 when not known) and returns. native_sim has no handler: a test calls it. */
void mf_port_crash_set_image(uint32_t image);
void mf_port_crash_fault(uint32_t pc);
/* Which thread runs which task (an mf_task_t: MF_TASK_APP, MF_TASK_AUDIO, MF_TASK_SUPERVISOR), so that the note of a fault names it (mf_safe_task). Needs no CONFIG_THREAD_NAME. The
 * owner of a thread says so once, after it creates it. `ids` is the table that mf_safe_task reads. */
void mf_port_task_set(uint8_t task, const void *thread);
const uintptr_t *mf_port_task_ids(void);

/* The encoder the recorder calls once per frame (core/mf_rec.h, mf_encode_fn): Opus where the library is built, a stand in otherwise. */
int mf_port_encoder_init(void);
int mf_port_encode(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap);

/* The wake up of the application loop. The loop sleeps in mf_port_wait() until one of these is posted or its next real
 * deadline comes, so tickless idle lets the CPU sleep between frames. Posting is safe from an interrupt. */
#define MF_WAKE_AUDIO BIT(0)          /* a 20 ms block is ready (the DMA or PDM interrupt, through the reader thread) */
#define MF_WAKE_BUTTON BIT(1)         /* the button changed */
#define MF_WAKE_BLE BIT(2)            /* a link event: connect, disconnect, a message, room to send more */
#define MF_WAKE_MOTION BIT(3)         /* the accelerometer's wake up interrupt */
#define MF_WAKE_ALL (MF_WAKE_AUDIO | MF_WAKE_BUTTON | MF_WAKE_BLE | MF_WAKE_MOTION)

/* The motion sensor (ports/zephyr/mf_motion_lsm6.c): init returns 0 when a sensor answered; poll is the interface's `motion` function */
int mf_port_motion_init(void);
bool mf_port_motion_poll(void *ctx);

void mf_port_wake(uint32_t bits);
/* Sleeps until a wake up bit is posted or `timeout_ms` has passed (UINT32_MAX: no deadline). Returns the bits posted, 0 for the timeout. */
uint32_t mf_port_wait(uint32_t timeout_ms);

/* Battery in millivolts, or -1 when the board cannot sense it (the benchmark wants the finer number; the application uses percent). */
int mf_port_battery_mv(void);

/* "opus" or "stub": which encoder this image carries (the benchmark labels its encode times with it). */
const char *mf_port_encoder_name(void);

/* What a relay does on the Bluetooth link, reported to the application. Called from the Bluetooth thread: keep them short. */
typedef struct {
    void (*connected)(const char *peer, void *ctx);
    void (*disconnected)(void *ctx);
    void (*received)(const uint8_t *msg, size_t len, void *ctx);   /* one whole message written by the relay */
    void (*pair_request)(void *ctx);                               /* a phone inside the window asks to pair: the owner's press is awaited */
    void (*pair_done)(bool ok, void *ctx);                         /* the pairing ended: bonded (true), or failed or cancelled */
    void *ctx;
} mf_port_ble_events_t;

void mf_port_ble_set_events(const mf_port_ble_events_t *ev);

/* Longest message the link carries in one piece (the relay protocol's messages are JSON text, see core/mf_proto.h). */
/* a signed set_policy with the buttons map is about 1.1 KB (docs/voice-ask-protocol.md section 7), so the limit is 1536. */
#define MF_PORT_MSG_MAX 1536u

/* The GATT identifiers of the relay service are final (core/mf_gatt.h, texzel_server/protocol/gatt.py). The legacy Omi storage service
 * (30295780-...) is deliberately not reused, because an old app would write its binary commands into a JSON parser. */
#include "mf_gatt.h"

#define MF_UUID_EXPAND(...) BT_UUID_128_ENCODE(__VA_ARGS__)
#define MF_SVC_UUID_VAL MF_UUID_EXPAND(MF_GATT_UUID_FIELDS(MF_GATT_SLOT_SERVICE))
#define MF_CMD_UUID_VAL MF_UUID_EXPAND(MF_GATT_UUID_FIELDS(MF_GATT_SLOT_COMMAND))     /* relay writes commands here */
#define MF_EVT_UUID_VAL MF_UUID_EXPAND(MF_GATT_UUID_FIELDS(MF_GATT_SLOT_EVENT))       /* device notifies messages here */
#define MF_DATA_UUID_VAL MF_UUID_EXPAND(MF_GATT_UUID_FIELDS(MF_GATT_SLOT_DATA))       /* device notifies segment chunk frames here */

#ifdef CONFIG_MF_SIM
/* How a test drives the native_sim stand ins (no radio, button or battery exist there). */
void mf_sim_ble_connect(const char *peer);                 /* a relay connects (and subscribes to notifications) */
void mf_sim_ble_disconnect(void);
/* As in the host stack, a disconnected connection is held for a while and a start of advertising is refused until it is released. After
 * `release_ms` the stack has room; with `report` it then calls the recycled callback, without it only the port's retry timer can notice. */
void mf_sim_ble_set_recycle(uint32_t release_ms, bool report);
void mf_sim_ble_write(const uint8_t *msg, size_t len);     /* the relay writes one whole message */
size_t mf_sim_ble_take(uint8_t *buf, size_t cap);          /* the oldest notified message, 0 when none */
size_t mf_sim_ble_take_data(uint8_t *buf, size_t cap);     /* the oldest chunk frame on the data characteristic, 0 when none */
void mf_sim_ble_set_mtu(size_t mtu);                       /* the ATT MTU of the link (247 by default) */
bool mf_sim_ble_pair(void);                                /* a phone asks to pair: false when the window is closed (refused); else the recorder waits for the owner's press */
bool mf_sim_ble_bonded(void);                              /* a bond is stored (the stand in starts bonded) */
void mf_sim_ble_set_bonded(bool bonded);                   /* a test puts the stand in in a known state: a bond is stored or not */
bool mf_sim_ble_window(void);                              /* the pairing window is open (what the core last told the port) */
unsigned int mf_sim_ble_unpairs(void);                     /* times the core asked to forget every bond */
uint32_t mf_sim_ble_interval_ms(void);                     /* what the core last asked the radio for; 0 is off */
size_t mf_sim_ble_mfg(uint8_t *buf, size_t cap);           /* the manufacturer data AD structure the core last set (core/mf_adv.h); 0 when none */
uint64_t mf_sim_audio_frames(void);                        /* frames the microphone has delivered */
void mf_sim_audio_tone(bool on);                           /* a phone plays the 1 kHz reference tone beside the microphone */
void mf_sim_audio_quiet(bool on);                          /* the room goes quiet (low level noise instead of the recording) */
void mf_sim_button_set(bool down);
void mf_sim_motion(void);                                  /* the motion sensor's wake up interrupt fires once */
unsigned int mf_sim_pulses(mf_pulse_t kind);               /* pulses played so far */
unsigned int mf_sim_cues(mf_cue_t kind);                   /* cues played so far (core/mf_cue.h) */
void mf_sim_update_set_cable(bool in);                     /* the USB cable is in (the default) or out */
bool mf_sim_update_usb_open(void);                           /* the SMP service on the cable takes requests (what the core last told the port) */
bool mf_sim_update_ble_open(void);                         /* the SMP service is shown (what the core last told the port) */
const char *mf_sim_update_floor(void);                     /* the version floor the application last gave the port */
int mf_sim_update_upload(const uint8_t *first_chunk, size_t len);     /* the first chunk of an upload offered to the check: 0, or the SMP code of the refusal */
void mf_sim_update_set_guard(bool on);                     /* the copy guard of a Standard CV1 and Clip is on from the next mf_app_init */
bool mf_sim_update_guard_battery_ok(void);                 /* the verdict on the cell that the application last gave the port */
void mf_sim_ble_fail_advertise(bool fail);                /* the controller refuses to advertise (the self test of a trial boot) */
void mf_sim_audio_dead(bool on);                           /* the microphone delivers no frame */
bool mf_sim_update_approved(void);                         /* a signed update_mode named an image and the window has not closed since */
void mf_sim_update_slot(const uint8_t *image, size_t len); /* the content of the stand in second slot (the image a peer uploaded) */
int mf_sim_update_state_write(void);                       /* `image test` offered to the gate: 0, or the SMP code of the refusal (the hash gate and the copy guard, as the board port does) */
bool mf_sim_wdt_expired(void);                             /* the hardware watchdog ran out: no feed for its whole timeout */
unsigned int mf_sim_wdt_feeds(void);                       /* feeds so far */
uint32_t mf_sim_wdt_timeout_ms(void);                      /* the timeout the application started it with; 0 when it did not */
void mf_sim_wdt_reset(void);                               /* the board resets: the next start reads "watchdog" (when it ran out) or "software" as its cause */
void mf_sim_wdt_set_cause(mf_reset_t cause);               /* what the chip will say at the next start */
void mf_sim_wdt_clear_retained(void);                      /* RAM after a power up: the retained bytes hold anything */
void mf_sim_wd_audio(bool expected, bool hung);            /* the microphone reader is expected to run, and has (hung) stopped checking in */
int64_t mf_sim_restart_at(void);                           /* the uptime in ms at the last restart that the application asked the chip for */
int64_t mf_sim_pulse_at(mf_pulse_t kind);                  /* the uptime in ms at the last pulse of this kind */
unsigned int mf_sim_restarts(void);                      /* restarts that the application asked the chip for (mf_wdt_t.restart) since the last mf_sim_wdt_clear_retained */
void mf_sim_audio_fail_init(bool on);                      /* the next mf_port_audio_init fails (a microphone that does not start) */
void mf_sim_audio_fail_power(bool on);                     /* audio.power(true) fails (the microphone's supply does not come up when it is switched on) */
void mf_sim_before_kv(void);                               /* called by mf_port_hal_init_kv: the stand in of the chip looks at the step that the note says the start has reached */
unsigned int mf_sim_kv_stage(void);                        /* the step (mf_stage_t) that the note said at the last call of mf_sim_before_kv */
void mf_sim_storage_fail_init(bool on);                    /* the next mf_port_storage_init fails (the card's supply does not come up) */
unsigned int mf_sim_storage_inits(void);                   /* how many times the application started the card's port */
void mf_sim_power_set(int pct, bool charging);
unsigned int mf_sim_power_offs(bool *wake_on_release);     /* power offs taken so far, and whether the last armed the wake on a release */
void mf_sim_card_rail_stats(uint32_t *downs, uint32_t *colds, bool *on);   /* CONFIG_MF_SIM_CARD_RAIL: supply cuts, cold starts, now */
#endif

#endif /* MF_ZEPHYR_H */
