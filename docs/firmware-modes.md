# How your recorder is protected

There is one mode. Every recorder image (Omi DK1, DK2, CV1 and ReSpeaker Clip) is always protected the same way, on the bootloader that the board ships with. Texzel never replaces a bootloader. There is no probe, no cable flash and no open case for an install or an update. Updates go over USB and over Bluetooth through the relay (the phone or the tray).

The protection comes from the firmware, the server and the phone. It does not come from the bootloader.

Nothing here has run on a board. A line says plainly what is built and what is not yet checked.

> A person with your recorder and a cable can install other firmware on the DK1, the DK2 and the Clip. Keep it with you.

## Per board

| | DK1, DK2 | CV1 | Clip |
|---|---|---|---|
| Bootloader | Seeed's UF2 bootloader (Adafruit nRF52). It checks no signature and no version. | Omi's MCUboot. Overwrite only. RSA-2048, the public sample key. It checks the version. | Seeed's MCUboot. Overwrite only. RSA-2048, the public sample key. It checks no version. |
| Update routes | USB: drag a UF2 file. This is Seeed's bootloader, our firmware does not run. Bluetooth: not feasible (no room to stage an image, no copy from staging, and the bootloader's own Bluetooth DFU skips our gate; `docs/ota-ble.md`). | Bluetooth through the relay (built). USB through our app, same gate (built). | Bluetooth through the relay (built). USB through our app, same gate (built). USB through Seeed's recovery (button and cable): exists, it is not ours. |
| What each route checks | The UF2 route checks nothing. Only the person who picks the file. | Signed `update_mode` command, upload check, copy guard, slot hash check, version floor, then MCUboot (sample key, version). | The same as the CV1. Then MCUboot (sample key only). The floor is the only version check. Seeed's recovery checks only the sample key. |
| Storage key (protects the device key `Kd`) | A hash of the chip id (FICR). Anyone who knows the chip id can make it. | The hardware unique key in the KMU. Software can not read it. | The same as the CV1. |
| Debug port lock | The app writes UICR.APPROTECT. | The app writes UICR.APPROTECT and SECURE_APPROTECT. The radio image locks the network core. | The same as the CV1. |
| A person with the recorder and a cable | Can install other firmware. It keeps `Kd` and the bonds. | Can not install without opening the case and a probe. The erase wipes `Kd`. | Can install other firmware through Seeed's recovery, case closed. |

## The protections

| # | Protection | What it gives | Where it stops |
|---|---|---|---|
| P1 | Sealed audio (`docs/sec10-protocol.md`) | The card, the Bluetooth link and the relay hold no readable audio. | About 240 ms of audio sits unsealed in RAM while the recorder records. |
| P2 | Signed commands (`docs/sec10-protocol.md` section 6) | Only the server starts the microphone, deletes, or opens an update door. | A held back command is valid until it expires. |
| P3 | In app update gate (`docs/ota-ble.md`) | On the routes that pass through our app, only the image that the server approved installs, and never an older one. | It does nothing for a UF2 drag (DK1, DK2) or Seeed's USB recovery (Clip). |
| P4 | Debug port lock written by the app | A probe can not read the flash or the RAM. A probe must erase the whole chip, and that wipes `Kd`. | See "Debug port lock" below. |
| P5 | Wraps erased after upload | After the server confirms the upload of a segment, the recorder overwrites the header of the segment (the S and V wraps) at once. A later leak of a server or phone key opens nothing that is still on the card. | Audio that is not yet uploaded stays as it is. |
| P6 | New `Kd` at every enrolment | An old stolen `Kd` stops working after the owner enrols again. | The owner must enrol again after a loss. |
| P9 | Relay and app checks before upload | A changed server file, a man in the middle, or a file for the wrong board never reaches the recorder. | Only on the relay route. |

## What is out of scope

| Board | Out of scope | Why this is acceptable |
|---|---|---|
| DK1, DK2 | A person with the recorder and a USB cable installs their own UF2 image. It keeps `Kd` and the bonds and can listen from then on. | These are development kits. Their bootloader takes any file by design. The person needs the recorder, the skill, and a way to give it back unseen. Past audio stays sealed. |
| Clip | The same, through Seeed's USB recovery with a cable and the button. | The same reasons. The debug port lock still stops a probe readout. |
| CV1 | A person opens the case, erases the chip with a probe and flashes their own image. | The erase wipes `Kd`. The server shows a new key. Opening the case leaves marks. |
| All | 240 ms of audio in RAM. A person who records with the recorder in their hand. The server and the phone themselves. A recorder that is not enrolled (it does not seal). | The firmware can not protect these. |
| ESP32-S3 boards | They do not seal and have no lock (`docs/sec10-protocol.md` section 9). | They are test boards. |

## Debug port lock

`MF_DEV=1` bench builds have no lock. Every other image of the DK1, DK2, CV1 and Clip has it.

**nRF52840 (DK1, DK2).** The app writes UICR.APPROTECT (`CONFIG_NRF_APPROTECT_LOCK`, `app/overlays/lock.conf`). Seeed's UF2 bootloader writes only the range 0x1000 to 0xE9FFF, so the UICR stays. Built: yes. NOT yet checked on a board: that the UF2 bootloader still starts and that UF2 updates still work with the lock on. A probe needs a full erase. That erase wipes `Kd` and the UF2 bootloader. The owner must have the bootloader hex file to restore it.

**nRF5340 (CV1, Clip).** The app writes UICR.APPROTECT and SECURE_APPROTECT of the application core (`app/overlays/lock.conf`). The radio image locks the network core (`SB_CONFIG_APPROTECT_LOCK` and `SB_CONFIG_SECURE_APPROTECT_LOCK`, `boards/<dir>/sysbuild/lock.conf`). The stock MCUboot runs before the app and does not touch the UICR. Built: yes. NOT yet checked on a board: that the stock bootloader starts with the lock on. The Clip's USB serial recovery (Seeed's MCUboot) does not use the debug port.

## Risks of an update

* **CV1: a power loss during the copy can still brick it.** The stock bootloader overwrites the old image. A cut in the first words of the copy leaves the CV1 with no image. The way back is a probe with the case open. The firmware starts the copy only with the cable in and the cell at 50 percent or more (`docs/stock-bootloaders.md` section 4a). Keep the cable in until the recorder advertises again.
* **An image that starts and then fails stays.** There is no trial boot and no revert. After three crashes in a row it starts in safe mode (Bluetooth, the keys and the update door only), so that a good image can still be sent from a phone (`docs/safe-mode.md`).

## How to build

    tools/mfb dk2        folder ~/.cache/mf-build/dk2
    tools/mfb cv1        folder ~/.cache/mf-build/cv1

One folder per image. There are no flavours. `tools/check_release_config` reads the image:

* all four nRF boards: sealing on, no diagnostics service, the watchdog on, the debug port lock on, no bootloader of ours built;
* DK1, DK2: the storage key is the chip id hash (the UF2 bootloader can not load the hardware unique key), and no update door in the app;
* CV1, Clip: the stock layout (`tools/check_stock_layout.py`: the partition map, overwrite only, the public sample key, no counter), the Bluetooth update door, and the lock of both cores;
* ESP32-S3 images: no sealing claim.

`tools/mfverify images` builds and checks every board.

## Related

`docs/ota-ble.md` the update gate. `docs/stock-bootloaders.md` the stock bootloaders. `docs/signing.md` what is signed. `docs/archive.md` the retired Secure mode.
