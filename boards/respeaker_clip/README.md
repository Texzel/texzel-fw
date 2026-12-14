# respeaker_clip (Seeed reSpeaker Clip)

nRF5340 plus nRF7002. Built on Seeed's `reSpeaker_Clip` board files (Apache 2.0), pulled as a west module in `west.yml`
(`modules/respeaker_clip`, tag v0.1.5). Its storage, microphone and button pins come from Seeed's board files and are confirmed when the
hardware arrives. Its motion sensor is still to check: the board file in Seeed's module has no node for one, so no driver is linked here and the Clip reports no motion events (the capability record says `motion: false`; set it true, in the shared fixture first, when a driver and IMU node exist).

after a serial recovery of the network core the Clip must stay powered for 30 seconds (NCS known issue NCSDK-11308), and an update marks the network
core image before the application image (NCSDK-34106, `docs/update-tests.md` finding 7). The Clip has no power off yet: its wake and shutdown go through the
nPM1300, which is not wired here, so the `power_off` command is refused.

Storage (corrected): recordings go to the **microSD card** inside the sealed case (Seeed's README: "microSD (FAT) + 64 Mbit external SPI flash
(LittleFS)"; a 2 GB card ships, "about 140 h" on Seeed's wiki, about 133 h at our Opus bitrate). The capability is an SD card, not user removable,
nominally 2 GB, and the application replaces the byte count with the size read from the card. Seeed's devicetree has no card detect line, so a missing
card shows as a failed mount. The 8 MB PY25Q64H SPI flash (OTA slots, about 6.8 MB of LittleFS for settings and the serial number) is not recording
storage and the capability struct has no entry for it. Seeed's firmware can export the card over USB mass storage (`AT+USB=on`) and unmounts it
meanwhile; our images never enable MSC, and a laptop must not mount the card while our firmware runs (see "Going back to Seeed's firmware" below). The factory FAT
files are replaced by the Texzel ring: back them up through MSC first.

`tools/mfb clip` builds it. The bootloader is the one Seeed ships (`docs/stock-bootloaders.md`).

Power wiring, all through nodes of Seeed's own devicetree, named in `mf.overlay`:

* The microphone's 1.8 V rail (nPM1300 LDO1) and the PDM level shifter (P1.14) are raised when the microphone starts and released when it
  stops. The port waits for the rail to settle and drops the first 100 ms of audio.
* The card's 3.3 V rail (nPM1300 LDO2, off at boot) is enabled before the first card access, and cut again while the card is idle (next section).
* The battery level comes from Nordic's nRF Fuel Gauge library with Seeed's profile of this 240 mAh cell (`battery_model.inc` in
  the module, included at build time, not copied), through `ports/zephyr/mf_fuel_gauge.c`: charge that has flowed, not the voltage alone. The nPM1300
  charger gives voltage, current, temperature and charge state once a minute; while nothing is recording, connected or charging the model is fed
  the known idle average (350 microamps, Seeed's measurement) instead of one reading of the awake processor. The old voltage curve is the fallback if the
  library does not start. The library's licence allows it on a Nordic circuit only (`docs/licences.md`). "Charging" is USB power present, or a charge in
  progress in the charger status register. Not done: saving the model's state across a reboot (the model restarts from the resting voltage), and
  Seeed's WiFi load compensation and display smoothing (no WiFi in this firmware).
* The vibration motor is on P1.06, through the nPM1300. Whether Seeed's board files leave the PMIC set up for it is a hardware check.

## Battery model

Tested without hardware: Twister `tests/zephyr/fuelgauge` (native_sim, 8 cases) runs our wrapper against a stand in for the library's API, with no Nordic code or
data: units, the sign of the current (negative while charging), the idle feed of the known average, the charger and USB state, the clamp and the failed start.
It proves the wiring, **not that the model follows the cell**: no recorded discharge exists, and no synthetic one is claimed.

Waiting on hardware (the battery model against a metered discharge):

1. Charge to full, then run the application image on battery for a day with the logging mode on and note the percent against time (the logging mode records the battery voltage and percent each minute).
   A real discharge file (voltage, current, temperature, percent once a minute) is the recorded data this package is still missing: save it under
   `tests/fixtures/battery/` with the unit name, and add a case to `tests/zephyr/fuelgauge` that replays it.
2. The percent must fall steadily and reach near 0 at the cutoff (Seeed shuts down at the voltage set in its application, 3.3 V class); a jump of more than 5 points between
   two readings with no load change is a fault to report.
3. Plug the cable in: the percent must not leap on the plug in (Seeed holds the display for two minutes because the terminal voltage rises by I times R; this port does not smooth
   the display, so note what it shows).
4. Reboot mid discharge: the model restarts from the resting voltage (the state is not saved), so the percent after a reboot under load may be low. Record the size of the step.

## Card power down in sleep

With no segment open in either lane and the card untouched for `CONFIG_MF_CARD_IDLE_S` seconds (10, 0 turns it off), the core
(`mf_store_sleep_if_idle`) syncs the ring and calls the optional storage interface's `power(false)`. The Zephyr port (`ports/zephyr/mf_storage_disk.c`) then sends
the card `DISK_IOCTL_CTRL_DEINIT`, marks the disk down and disables LDO2 (`sd-supply`). The next card access (a relay reading the table or a segment, the
recorder opening one) enables LDO2 again and initialises the card from cold, which the port does on its own, so no caller has to remember to wake it. The
recorder also wakes the card at the first voiced frame and at a button press (`mf_store_wake`), so the start up time of the supply and of the card's own
initialisation is not spent inside the call that opens the segment (the pre-roll holds the speech meanwhile). Always recording mode never sleeps the card (a segment is
always open). The logging mode's diagnostics writes go straight to the port and keep the card awake while they run.

Tested without hardware: host `tests/test_sleep.c` (7: idle time, nothing lost when the supply goes, cold start on the next access, no sleep with a segment open or
without a switched supply, 50 sleep and wake cycles, wake ahead of the access, the recorder waking the card before the onset) on a simulated card whose supply drops
unsynced writes; Twister `tests/zephyr/sleep` (the whole application on native_sim with a switched simulated supply: record, quiet, supply off, speech, supply on, every segment
verified against its hash, a relay connecting wakes the card).

Waiting on hardware (the card power down in sleep):

1. Build the application image (`tools/mfb clip`) and flash it. With the serial console build (`MF_SERIAL=1 tools/mfb clip`) watch for `card supply off` about 10 s after speech
   ends and `card supply on` followed by `card up` at the next speech.
2. Measure the saving: the cell lead needs a PPK2 (opening the case). Idle with the microphone off and the card asleep against `CONFIG_MF_CARD_IDLE_S=0`
   (card always on). The difference is the card's idle current (a microSD idles at tens to a few hundred microamps, the nPM1300 LDO2 itself some microamps). Without a PPK2 the 8 hour idle soak of
   section 7.5 gives an order of magnitude only.
3. Time the wake: from the first voiced frame to `card up`. If it exceeds the pre-roll (the default holds about 3 s of Opus) or loses samples (`mic.lost_samples`), raise
   `CONFIG_MF_CARD_IDLE_S` or disable the sleep. A card that fails to initialise from cold shows as a mount error note to the relay and is retried at the next card poll.
4. Cycle test: record speech ten times with 30 s pauses, then run `mfdiag` and read every segment back through a relay; all hashes must match (the simulated version of this passes).

On board checks wait for hardware: that the microphone produces audio after the rail comes up, the settle time, the card powering up from
cold, and the battery percent against a metered discharge.

## Going back to Seeed's firmware

Not every step has been run on a unit, so treat this as the route and check each step.

1. Enter the serial recovery: hold the button while you plug in the USB cable. This works from any firmware, including one that crashes. `lsusb -d 2886:8069` lists the bootloader.
2. Upload Seeed's image for the version the unit reported before you flashed it. The production package (`clip-<version>-production-ota.zip`) is the field image:

        nrfutil mcu-manager serial image-upload --firmware clip-<version>-production-ota.zip --serial-port /dev/ttyACM0
        nrfutil mcu-manager serial reset --serial-port /dev/ttyACM0

3. Check with `AT+VERSION` over Bluetooth. `AT+SN?` must still show the serial number. If it is gone, write it back with `AT+SN=<sn>,<mac>`. Write the serial number down before you start.
4. Our firmware keeps its recordings in a ring on the card, which is not a file system, so Seeed's firmware cannot read it. Give the card a FAT32 file system again. With the case shut, use the factory firmware's `AT+FORMAT`. With the case open and a card reader, run `mkfs.vfat -F 32` on the card, and check the device name with `lsblk` first, because a wrong name destroys a disk.
5. If the bootloader rejects every upload with a signature error, the unit carries a different key than the one the image was signed with. Stop and ask Seeed. Their note says that a unit with their production key accepts only their own release files.
6. The last resort for a unit that does not start is SWD with Seeed's full `merged.hex`, which needs a probe and an open case.

Before you flash our firmware the first time, back up what you can: the factory card (over USB mass storage with the factory firmware, never while our firmware runs) and the output of `AT+VERSION` and `AT+SN?`. A byte for byte backup of the flash is not possible without a probe.
