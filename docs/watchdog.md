# The watchdog

The images had no watchdog. A hung image stayed hung until someone pressed the button or pulled the battery. Now the chip resets a hung image, and the boot reason is in the capability record.

## How it works

* **Hardware.** The nRF WDT (DK1, DK2, CV1, Clip) or the ESP32-S3 timer group watchdog (MWDT0, the one ESP-IDF calls the task watchdog). One channel, reset the whole chip, timeout 20 s (`CONFIG_MF_WDT_TIMEOUT_MS`). It runs in sleep and stops only in System OFF. On the nRF it pauses while a debugger halts the core. Code: `ports/zephyr/mf_wdt.c`.
* **Supervisor.** `core/mf_watchdog.c` decides when to feed. A thread of its own (`mf_wd`, priority above the recorder) looks every 2 s. It feeds the chip only when every loop that must run has checked in during the last 10 s. Two loops are watched:
  * `app`: the application loop. It checks in at the end of each pass and always wakes within 2 s.
  * `audio`: the microphone reader thread. It is watched only while the microphone runs, and it returns at least every 100 ms.
* **Start up.** The watchdog starts before Bluetooth, the card, the microphone, the card mount and the boot hold. The start up feeds it by hand. A start up that hangs is reset too, and the step that it hung in is in the crash note (`docs/safe-mode.md`).
* **A stall that ends.** A loop that is back before the chip runs out is fed again. Nothing resets.
* **Time to reset.** A hang resets the chip 20 to 32 s after the loop stopped (10 s stale time, up to 2 s to the next look, 20 s hardware timeout). `tests/test_watchdog.c` checks the bound on the real supervisor code.

## A start up that fails

There is no trial boot and no revert: the stock bootloaders do not have them (`docs/stock-bootloaders.md`). What the recorder does instead is in `docs/safe-mode.md`: a crash, which includes every watchdog reset, is counted in a note in RAM. After repeated crashes the next start leaves out the part that failed, and then starts in safe mode.

A start up that fails does not end the recorder any more, except for the one part that nothing can replace. A card, a microphone or an encoder that does not start is replaced by a stand in, the fault goes in the capability record, and Bluetooth stays up. Only a failed Bluetooth start ends `mf_app_init` with an error. The supervisor thread does not start then, so nobody feeds the hardware watchdog (it started before Bluetooth). The chip resets after 20 s, and the crash count goes up with each reset.

## Normal running

A hang resets the chip and the same image starts again. The supervisor writes which loop was stuck into 8 bytes of RAM that survive the reset (a variable with a marker and a check, next to the crash note: on the CV1 and the Clip in the reserved RAM area that the stock loader does not write, on the other boards a plain `noinit` variable, see `docs/safe-mode.md`). When the stuck loop runs again before the chip is reset, the supervisor takes the record back, both the stuck loops and the `stale` mark, so a stall that ended is not read as a watchdog reset at the next start. The next start reads the chip's reset cause and that record, and the capability record carries:

    "boot_reason": {"cause": "watchdog", "count": 2, "stuck": ["app"]}

* `cause`: `power`, `pin`, `software`, `watchdog`, `brownout` or `other`. The field is left out when the chip does not say (native_sim, no watchdog node).
* `count`: watchdog resets in a row. Any other cause starts the count again. Only with `watchdog`.
* `stuck`: the loops that were stuck. Left out when none was named. That happens when the supervisor itself hung, or the start up did.

A bootloader in front of the image may clear the chip's cause bits before the image reads them. A valid retained record that names a stuck loop then stands in for the cause. Check this on a board with the stock bootloader (see the hardware checks below).

The log says the same (`LOG_ERR` at the start, `LOG_ERR` when the feed is first withheld).

## Dev builds

`MF_DEV=1 tools/mfb <image>` leaves the supervisor and the hardware watchdog off (`app/overlays/dev.conf`, `CONFIG_MF_WATCHDOG=n`). A core that a person has stopped to look at must not be reset under their hands. The nRF WDT pauses while a debugger halts the core, but the ESP32-S3 watchdog and a stop by other means do not. `MF_DEV=1 MF_WDT=1` puts it back, to test it. The reset cause and the retained record are still read and reported. `tools/check_release_config` fails an image that lacks `CONFIG_MF_WATCHDOG=y`, so a dev build is never a release. The standalone benchmark images (`bench/`) have no application and no supervisor.

## Tests

* Host: `tests/test_watchdog.c` (supervisor, retained record, boot reason, capability JSON).
* native_sim (Twister, `tests/zephyr/app/src/test_watchdog.inc`): a healthy image is fed, a hung image is reset and reports `boot_reason`, a hung microphone reader is named, a cleared cause does not hide a watchdog reset.

## Hardware checks (waiting for a board)

Use a cable with a serial console (`MF_SERIAL=1`).

1. **Healthy.** Run 30 minutes with a phone connected and a recording running. No reset. The capability record has no `boot_reason.count`.
2. **Hung loop.** Build with a test hook that spins the application loop (or stop it with a debugger break and run on, with the debugger detached). The serial log shows `watchdog: app stuck` after about 12 s, and the board restarts 20 to 32 s after the spin began. The next capability record says `cause: watchdog`, `stuck: ["app"]`, `count: 1`.
3. **Cause survives the bootloader.** Repeat check 2 on the CV1 or the Clip (the stock MCUboot in front). If `cause` is `watchdog` the chip's bits survive. If the log says the cause came from the record, note it here: the fallback works.
4. **Microphone reader.** Hold the reader thread in a test hook while the microphone runs. The log says `audio stuck`, the board resets, `stuck: ["audio"]`.
5. **Power off.** Power off with the button. The board must not reset itself in System OFF (leave it 10 minutes).
6. **Charging and sleep.** Leave the board idle on the charger for an hour, then on the battery for an hour. No watchdog reset (the loop wakes at least every 2 s).
7. **Dev build.** `MF_DEV=1` image: a spinning loop is not reset.

Whether the crash count and the crash note survive the bootloader is the same question as check 3 here, and only a board answers it.
