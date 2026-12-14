# xiao_esp32s3 (Seeed XIAO ESP32S3 Sense)

A supported target, on the same footing as the two ESP32-S3 reference boards (`boards/esp32s3_i2s`, `boards/esp32s3_pdm`).
Upstream Zephyr's ESP32-S3 support in the second west workspace (`docs/building.md`), `ports/zephyr/` unchanged, the microphone on the
DMIC driver of this module (`drivers/dmic/README.md`). Build: `tools/mfb esp32s3` (benchmark image: `tools/mfb bench-esp32s3`).
Zephyr board: `xiao_esp32s3/esp32s3/procpu/sense`.

ACL flow control is on with a 255 byte receive buffer, the preferred supervision timeout is 4 s, Zephyr's Bluetooth host has the fix for a failed
HCI send (`patches/zephyr_esp`), and the SD card's reply to CMD12 is decoded. `mic.lost_samples` over an hour decides whether the DMA reload of the
microphone driver needs a chained block. The board has no power off.

## Pins

| Part | Pin |
|---|---|
| Microphone PDM clock (the receiver's clock output, I2S0 WS) | GPIO42 |
| Microphone PDM data | GPIO41 |
| Microphone SELECT | GND (left slot) |
| Card CS | GPIO21 (the user LED shares it) |
| Card MOSI, SCLK, MISO | GPIO9, GPIO7, GPIO8 (SPI2, the board's own devicetree) |
| Button | BOOT (GPIO0) |
| Console | the USB C port (USB serial and JTAG controller) |

The camera connector is not used: `mf.overlay` disables `lcd_cam` and `i2c1`, because the camera owns the GDMA channel (2) the microphone takes.

## What it uses

* The DMIC driver in PDM mode, mono, left slot. The receiver's hardware filter makes 16 bit samples, so a 20 ms block at 16 kHz is 640 bytes of
  DMA, and the PDM clock is 1.024 MHz (64 times the rate), inside the 1 to 3.5 MHz the application asks for. This is the register
  sequence `pdm_16k_mono_left` of `tests/driver`, compared against ESP-IDF's own driver.
* The card as the generic disk backend (SDHC over SPI2, disk `SD`).
* Bluetooth modem sleep on the main crystal: the board has no 32.768 kHz crystal.
* Power management and Opus (`docs/building.md`, "ESP32-S3 power management").
* `capability.c` follows the shared fixture `capability_xiao_esp32s3.json`: no card detect line and no battery sensing (Zephyr knows no battery divider), both false since 24/11/2026.

## Tests

* Build: the image links with the DMIC driver, the 8 MB flash and the dram0 region within bounds (`tools/mfb esp32s3`).
* `tools/check_esp_boards.cmake` (ctest `esp_boards`): the overlay keeps its `dmic0` alias, the driver's compatible, the DMA channel, the
  microphone mode and a legal down sampling; the configuration keeps the DMIC, DMA and modem sleep options; the README keeps its bring up list.
* Twister `texzel.dmic.pdm.xiao.native_sim` runs the audio path of the DMIC suite with the XIAO's configuration (PDM, mono, 16 kHz, 20 ms blocks).
* Register writes: `tests/driver`, case `pdm_16k_mono_left`.

## Bring up checklist

Waiting on hardware: every step below. Do them in order when the board arrives. Nothing here has run on silicon.

1. Build and flash: `tools/mfb esp32s3`, then `west flash -d ~/.cache/mf-build/esp32s3` (hold BOOT while plugging in USB if the board does not enumerate).
   Open the serial console on the USB C port. Expect the boot log and "Texzel".
2. Card: insert a FAT32 microSD card in the Sense board's slot. Expect the log line that the disk `SD` initialised. A blank card waits for the owner (formatted by a relay).
3. Microphone: run `tools/mfb bench-esp32s3` and flash it. Read `mic.noise_floor`, `mic.gain` and `mic.snr` against the reference tone, and
   `mic.lost_samples` (must be 0). If the signal is silent, swap the two PDM pins in `mf.overlay` or set `mic-slot = "right"`; if it is too
   quiet or noisy, try `pdm-downsample = <16>` (2.048 MHz).
4. Start up time: the application drops the first 100 ms of audio. Record the real settle time of the MSM261D3526H1CPM from the benchmark and shorten or lengthen that.
5. DMA keeping up: `mic.gap_events` and `mic.longest_gap_samples` over 30 minutes with Bluetooth connected and the card writing.
6. Bluetooth relay session: pair with a relay, read the capability record, record a memo, read a segment in chunks, `mark_sent`, `confirm`.
7. Sleep current: with a USB power meter or a PPK2 on the 3V3 pin, idle with the radio asleep (modem sleep on) and while recording.
   Compare with the `esp32s3_pdm` numbers. Wakeup counts come from `tests/zephyr/wake` and the benchmark image.
8. Power management and Opus: the encode time per frame and the CPU load of Opus on Xtensa from the benchmark, and the current with `CONFIG_PM`.
9. Battery and card detect: both are false in the capability record. If the wiring turns out to have either, change the fixture in the Texzel server first.

## Going back

The board is a general development board with no maker's recorder firmware to go back to. Flash any other program with `esptool` or `idf.py flash`.
