# omi_cv1 (Omi consumer)

nRF5340 plus nRF7002 Wi-Fi (Wi-Fi only on USB power, never on battery).

* Storage: 512 MB of soldered SD NAND, a stated limit of about 33 hours. The storage full warning comes earlier and "only while
  charging" is not offered by default.
* T5838 microphone with hardware wake on sound.
* LSM6DS3TR-C motion sensor.

The existing Omi board files, MCUboot options and radio image moved here and build on NCS 3.3 (`tools/mfb cv1`, board files in
`board/`, sysbuild options in `sysbuild/`).

Updates: the partition map is static, `sysbuild/pm_static_stock.yml`, the map of the Omi bootloader already installed on a CV1 (it
builds unchanged on NCS 3.3; the first version of this port took it for refused and used a dynamic map, which also let the linker's RAM
run over the retained RAM node of the board). The application and the network core update in one operation, overwrite only (the bootloader the board ships with copies the image, no trial and no revert: `docs/stock-bootloaders.md`),
with both second slots in the external flash. The Bluetooth update gate of the application is in `docs/ota-ble.md`.

Partition layout (`docs/cv1-bootloader.md`): the end of the application's flash is Omi's pinned layout (24 KB kept free at 0xf6000 for
a stock file system, the settings pinned at 0xfc000). The bootloader is the one Omi ships. Texzel does not replace it.
Power off is on: `CONFIG_POWEROFF=y`, the wake is the button.

Signing (`docs/signing.md`): NCS 3.3 only allows a network core update together with network core secure boot (b0n). `tools/mfb cv1` signs the application image with MCUboot's public sample key, which the bootloader that Omi ships trusts, and the radio image with the SDK key. The debug port of both cores is locked (`sysbuild/lock.conf`, `docs/firmware-modes.md`). `MF_DEV=1 tools/mfb cv1` makes a bench build without the lock. Whether the radio image's key is the one that b0n trusts, and what the network core accepts, are not decided; do not flash a board with this image before they are. The motion sensor is `ports/zephyr/mf_motion_lsm6.c`, on the INT1 line of the node `lsm6ds3tr_c` (`boards/xiao_sense/README.md`, "Motion sensor"). On board checks wait
for hardware (the update itself, the stock MCUboot copying both images, the retained RAM surviving a reboot).

## The sleeping microphone (wake on sound)

**Off in a normal image.** Build with `MF_MIC_SLEEP=1 tools/mfb cv1` to try it. It goes on by default only when a board has shown that it saves power and that the
speech it misses is acceptable.

**This has not run on a board.** It is tested on a computer (host suite, native_sim with a fake WAKE pin) and it builds. Every number about the
hardware below comes from the TDK datasheet DS-000383 v1.2 or is marked as an assumption. What to measure on a board is named in the sections below. The first thing to look at on a board is the WAKE pin: one owner reported two pendants whose WAKE line went high at
once, every time (one report, not proven). The firmware is built for that case (below).

### What it does

The T5838 has a mode, AAD A, in which it draws about 20 microamps with its clock stopped (running in high quality mode it draws 310 to 340) and raises the
WAKE pin when the sound passes a threshold that the chip sets, from 60 to 97.5 dB SPL in steps of 2.5 dB. The image uses it so that the microphone, the PDM
peripheral and the recorder's frame work stop in a quiet place. `CONFIG_MF_MIC_SLEEP=y` turns it on (`app/overlays/micsleep.conf`,
added by `MF_MIC_SLEEP=1`). Without it the image listens all the time. There is no field for it in the relay protocol (texzel-proto is pinned). A
server setting would need a new boolean in the detector part of `set_policy` (`mic_sleep`), the field in the schema and the fixtures of texzel-proto, a
switch on the server's Devices page, and the signed command already in place. Nothing else.

The decision is `core/mf_micsleep.h` (plain C, host tested). The hardware is `ports/zephyr/mf_audio_dmic.c`. The application joins them in
`app/src/mf_app.c` (`mic_sleep_step`). Pins, as the board file and the datasheet have them (checked: `boards/omi_cv1/board/boards/omi/omi_nrf5340_cpuapp.dts`
lines 57 to 72 and `omi-pinctrl.dtsi` line 39, datasheet pins 4 and 5): PDM_EN P1.04 (the 1.8 V rail of the microphone and its level shifter, on while it
sleeps), WAKE P1.02, THSEL P1.05, PDMCLK P1.01, DIN P1.00. All are in the `/zephyr,user` node of `mf.overlay`.

**The microphone's power pin.** Before this work nothing in the image drove PDM_EN (P1.04): the board file only names it (a `nordic,gpio-pins` node that
no driver uses), and `mf.overlay` had no `pdm-enable-gpios`, which is the property `ports/zephyr/mf_audio_dmic.c` reads to switch that rail. The only
gpio hog of the board is the SD card's, P1.10. Now `mf.overlay` names P1.04 in `pdm-enable-gpios`, so the rail goes on with the microphone (this also
makes recording possible on a CV1 whose rail nothing else raises). This was found by reading the files, not on a board.

### When it sleeps

* Never while the recorder is busy: a segment or a memo is open, a commanded capture runs, an Ask or a listen is open, the detector is in speech or its
  hangover, or the mode is `always_record` or `push_to_talk` (`mf_rec_busy`). Never while the button is down. Any of these wakes it in the same pass.
* Only when the detector has learned the background (10 s) and has heard no voiced frame for 15 s (`CONFIG_MF_MIC_SLEEP_HOLD_S`).
* Only when the background is quiet enough for the hardware to tell speech from it. The threshold it arms is the background plus 12 dB
  (`CONFIG_MF_MIC_SLEEP_MARGIN_DB`), rounded up to the chip's 2.5 dB steps, and never below the chip's 60 dB. If that would pass 75 dB SPL
  (`CONFIG_MF_MIC_SLEEP_MAX_SPL_DB`, the level Omi tuned) the place is too loud and the microphone listens all the time. The conversion from the detector's
  level to dB SPL uses the datasheet's sensitivity, minus 41 dB full scale at 94 dB SPL, so a detector level of 0 dB is 138 dB SPL with the PDM gain at 0 dB. The
  board sets the gain: `mic-gain = <0x3C>` in `mf.overlay` is +10 dB, as Omi runs the CV1 (0x28 is 0 dB, 0.5 dB a step; the port writes it to the peripheral
  at start and at each wake, `ports/zephyr/mf_audio_dmic.c`). The application takes the same number off the offset (128 dB SPL for a detector level of 0 dB), so the
  thresholds stay what the text says. `tools/check_board_conf.cmake` fails a build whose `mic-gain` is above 0x50. The gain also changes what the detector hears:
  its numbers (9 dB above the background, the learned floor) were set at 0 dB, and the +10 dB is Omi's own value, not tuned here (check 10 of the hardware list).
* It wakes by itself at least every 10 minutes (`CONFIG_MF_MIC_SLEEP_SAFETY_S`). Reason: the threshold was set from a background that may have changed, and a
  quiet place can leave soft speech under a threshold that was right an hour ago. A wake for this reason counts for no back off.

### Back off, and the pin that wakes at once

* A wake on sound after which the detector heard no speech raises the threshold one step (up to four, 10 dB, and never past 75 dB SPL). If the sleep before
  it was shorter than the hold it followed, and the detector did not hear a voiced frame either (a rumble that only the hardware hears), the hold doubles, up to
  10 minutes. A wake with speech, or any speech while it listens, resets both. A sleep that lasted long never lengthens the hold. This is how a street with
  bangs does not flap, and a bang a minute does not keep it awake for ever.
* A wake within one second of the hardware arming counts as a wake at once, and so does a WAKE pin that is high as the hardware arms. After **three** in a row
  the firmware gives up: sleep is off until the next start (`ms_off` is `wake_stuck`), the microphone listens all the time, and it never loops. The audio
  that three tries cost is about 40 ms each, plus about 90 ms once for the eight register writes of the first try (the unlock and the filter are written
  once and kept while the supply stays on). That is an estimate from the write timing of the datasheet (about 11 ms a write), not a measurement.
  The health data counts them in `wk_fast` (and in `wk_no` for the empty ones), per minute, in the logging mode (`docs/diagnostics.md`).
* If the hardware cannot be armed (a pin that is not ready, a write that fails) the port restarts the microphone, sleep is off for good (`setup_failed`).
  If the restart after a wake fails, it is tried again at 0.5 s, and after three tries every 2 s for ever, and sleep is off for good (`wake_failed`). The
  port tells the supervisor to expect the reader as soon as it starts a restart, so a microphone that should run and does not is caught by the watchdog
  supervisor (`docs/watchdog.md`, MF_WD_AUDIO) after 10 s, while a microphone that sleeps on purpose is not expected to give frames and is never reset for it.

### The first words, and what is lost

Audio from before the wake does not exist. The pre-roll is emptied at each sleep (what it holds ends before the sleep), and fills again from the first frame
after the wake. The detector needs about 240 ms of voiced frames to start a recording, so the recording that follows includes everything from the first
frame after the wake. What is lost, from the moment the WAKE pin rises:

| Step | Time | Where it comes from |
| --- | --- | --- |
| WAKE edge to the application loop running | up to about 1 ms | assumption (the interrupt posts a wake up bit, the loop is tickless) |
| `dmic_trigger(START)` | up to about 1 ms | assumption |
| The microphone wakes: from the clock to an output within 0.5 dB of its settled level | 6 ms | datasheet, table 7, "Wake-Up Time" |
| The PDM peripheral's filter | assumed to be 4 ms or less | assumption, covered by the next line |
| The start of the first block that is zeroed (`WAKE_MUTE_SAMPLES`) | 10 ms (160 samples) | design: 6 ms of the datasheet and the filter, rounded up |

Expected loss after the pin rises: about 1 + 1 + 10 = **12 ms**. Today's cold start of the microphone (`start()`) costs 10 ms of settle time and 100 ms of dropped
blocks, 110 ms and more, which a wake from this sleep does not pay because the supply never went off. The first frame reaches the detector about 20 ms after
the restart (a block is 20 ms), which is delay and not loss. On top of the 12 ms comes the part of the speech that was below the threshold: the chip raises
WAKE when the sound passes the threshold, and a soft first consonant can be under it. That part cannot be computed. It depends on the threshold (60 dB SPL at
the lowest) and on how the wearer speaks, and it is the number to measure. A press of the button loses less: the
press itself is held until the first frame (`mf_ms_button`), and a person speaks later than the press.

**What is worse than a microphone that never sleeps, plainly:**
* Speech that never reaches the threshold is not heard while it sleeps. The chip's lowest threshold is 60 dB SPL. Quiet speech from a person a metre or
  more away is about 55 to 60 dB SPL, so it can be missed in a sleep that a listening microphone would have caught. This is the real cost. It is why the
  place decides, why the microphone wakes every 10 minutes, and why the line in `mf.conf` can be removed.
* The WAKE circuit listens to everything below its filter corner (2.0 kHz, from Omi), with no high pass filter, so low rumble that the detector ignores
  can wake it. The back off above answers that.
* About 12 ms (and the part below the threshold) of the first words after each wake.

**Better than Omi's version** (from reading its code, not from running it): the threshold follows what the speech detector learned instead of one fixed 75 dB
and a fixed loudness for the silence; the detector keeps its background across the sleep; the sleep is entered with at most one register write, not nine, and
with no 800 ms settle after it; the unlock is written once per power on; a wake restarts at once and without the cold start's 100 ms; the supervisor, the gap
counter and the pre-roll are told about the sleep; the back off is by the usefulness of the sleep; a wake pin that is high at once is given up, and the
health data counts it; a failed wake never leaves a dead recorder. Equal: the chip mode (AAD A), the 2.0 kHz corner, the parking of the lines, the idea of a
hold. Worse: nothing known, but that it has not run on a board and Omi's has.

**Modes of the chip that were considered.** AAD D1 keeps the clock at 768 kHz in Low Power mode and the microphone sends audio at once (no wake loss at all),
but it draws 137 microamps, and, as far as is known (not checked against the nRF5340 data sheet), the PDM peripheral cannot make a clock below about 1 MHz, so it is probably not reachable here. AAD D2 draws 110 microamps and
filters to the voice band (165 to 905 Hz, digital), which would stop rumble from waking it, but costs five times the current of AAD A and needs
the digital registers and thresholds that nobody has tuned on this board. The high quality and low power run modes have the same 6 ms wake time. AAD A is the
choice. If the board shows many false wakes from rumble, AAD D2 is the next thing to try.

## Going back to Omi's firmware

The CV1 keeps Omi's own bootloader, and Texzel does not replace it. Our image is signed with the sample key that this bootloader trusts. To go back, install an image of Omi's firmware by the route that Omi's own updater uses. This has not been checked on a board. A power loss in the first few bytes of the copy can leave a CV1 with no image, and then only a probe on the open case brings it back (`docs/firmware-modes.md`). Keep the cable in until the recorder advertises again.
