# xiao_sense (Omi DK1 and DK2)

Seeed XIAO nRF52840 Sense. 256 KB of RAM is the tightest target, so it sets the smallest pre-roll and stall buffer.

* DK2: microSD on the Adafruit 5769 Audio BFF (SPI3 at 24 MHz), no card detect line, amplifier on the BFF. The card slot comes from
  the overlay of the current firmware (`texzel-app/omi/firmware/omi/boards/xiao_ble_nrf52840_sense.overlay`), moved here (`tools/mfb dk2`, `tools/mfb dk1`).
* DK1: no card, or an add on.
* PDM microphone on the XIAO, software speech detection only (no hardware wake).
* Motion: LSM6DS3TR-C at I2C 0x6a, INT1 on the node's `irq-gpios`. `ports/zephyr/mf_motion_lsm6.c` sets the sensor to 26 Hz low power with the wake up
  engine, and its interrupt is the "picked up or moved" trigger: advertising goes back to fast (as for speech or a button) and the speech detector learns the
  background quickly for five seconds (`mf_vad_relearn`, never while speech is active). The processor reads nothing between events.

## Motion sensor, waiting on hardware

Tested without a board: `tests/test_motion.c` replays synthetic accelerometer traces (still, walking, a pickup, one knock, a slow tilt; `tests/fixtures/motion/`,
`make_motion_fixtures.py`) through `core/mf_motion.c` and measures the speech detector's background estimate with and without the hint (about 1250 frames to
catch up without it, about 20 with it, on a quiet room then a street); `tests/zephyr/app` checks the wiring on native_sim (advertising back to fast), and
`tests/zephyr/port` the simulated sensor. The register values come from ST's datasheet and have not run on silicon. **The traces are not recordings.**

On the board, in this order:

1. The log line `motion: LSM6DS3TR-C wake up threshold 2/64 of full scale` appears at start. `no LSM6DS3TR-C answered` means the sensor's supply or bus is wrong (WHO_AM_I must read 0x6a).
2. Pick the device up from a desk: advertising returns to the fast interval within a second. A desk knock and a passing person should not (raise `CONFIG_MF_MOTION_WAKE_THS` if they do).
3. Measure the current with the sensor in this mode against a build with `motion` off (`CONFIG_MF_MOTION_WAKE_THS` cannot disable it: remove the devicetree `irq-gpios` to test), and note the difference.
4. Save a real trace (walking, a pickup, a desk) in the CSV format of `tests/fixtures/motion/` and add it to `tests/test_motion.c`, so the thresholds in `core/mf_motion.h` rest on recordings.

## Pins the board needs set (from Seeed's XIAO nRF52840 wiki, facts only)

* **P1.10, microphone rail.** The board's devicetree has no `regulator-boot-on` for it, so it is off after boot. The overlay names the node `mic_rail` and
  sets `mic-supply` in `/zephyr,user`, so `ports/zephyr/mf_audio_dmic.c` switches it on with each recording and off after, which also saves idle current.
* **P0.14, READ_BAT.** Held low by a devicetree `gpio-hog`, always. With it high, P0.31 (the battery divider's tap) can reach its 3.6 V limit and be
  damaged, and never while charging. Low means the divider is on, about 3 uA. The battery code never drives the pin.
* **P0.13, charge current.** Left as an input, so the charger runs at 50 mA, which is right for the 250 mAh cell (0.2 C). Seeed's wiki: low gives
  100 mA; never drive it high. 100 mA is the most that this charger gives. For a cell of 400 mAh or more, build with
  `MF_CHARGE=100 tools/mfb dk2` (`charge_100ma.overlay`). The default stays at 50 mA.
* **P0.17, charge status.** Open drain, low while charging. The overlay adds the internal pull up, so it reads high when not charging.
* **QSPI flash P25Q16H.** Unused. It draws about 10 uA unless it is suspended, so `CONFIG_PM_DEVICE=y` and `mf_hal_init.c` put it in deep power down
  once at start (the method of zephyr PR 109278, not its code).

Checked on every build by `tools/tests/test_board_dts.py` (part of `tools/mfverify images`).

Holds the devicetree overlay, the Kconfig fragment and the capability defaults. Nothing here is shared with another board.
On board checks wait for hardware.

## Going back to Omi's firmware

The DK1 and DK2 keep the UF2 bootloader of the board. Our firmware does not replace it. To go back, put the board in its bootloader mode (double press of the reset button) and copy Omi's UF2 file to the drive that appears. This has not been checked on a board with the debug port lock on (`docs/firmware-modes.md`). A full erase with a probe removes the UF2 bootloader as well, so keep its hex file.
