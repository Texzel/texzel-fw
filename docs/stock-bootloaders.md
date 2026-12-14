# The stock bootloaders of the CV1 and the Clip

There is one mode (`docs/firmware-modes.md`). The Omi CV1 and the ReSpeaker Clip install and update on the bootloader that the board ships with. It needs no probe, no cable flash and no open case. A build holds the signed application image and the signed network core image. It never builds or ships a bootloader.

The own bootloader of the old Secure mode is retired (`docs/archive.md`).

Nothing here has run on a board. The numbers come from the sources named below. Anything that no source confirms is marked **UNCONFIRMED** and needs a check on a board.

## 1. The stock layouts and where each number comes from

### Omi CV1 (nRF5340, board `omi/nrf5340/cpuapp`)

Sources, all from Omi's firmware repository `BasedHardware/omi` (checked at commit `0fb49728`, 23/11/2026), under `omi/firmware/`:

* `boards/omi/pm_static.yml` (the partition map)
* `omi/sysbuild.conf` and `omi/sysbuild/mcuboot.conf` (the bootloader options)
* `bootloader/mcuboot/root-rsa-2048.pem` (the key) and `bootloader/cv1-bootloader-policy.json` (the 64 KB region and the key hash)
* `docs/cv1-bootloader.md`, `docs/cv1-manufacturing-and-field-recovery.md` (the 13 flash areas the loader holds, read from the factory image) and `docs/ota-bootstrap-contract.md` (what the loader does on a power cut and what recovery it has)

The build is NCS 2.9.0 with MCUboot `12e5ee106034972b0f1074d6f2261b2b39d1501b` (`docs/ota-bootstrap-contract.md`, `docs/cv1-bootloader.md`).

| Item | Stock value | Source |
| --- | --- | --- |
| MCUboot | 0x0 to 0x10000 (64 KB). Its initialised bytes end at 0xcddc (factory 3.0.8) or 0xcebc (3.0.19) | `pm_static.yml`; `cv1-bootloader-policy.json` (`region_end` 65536); `cv1-bootloader.md` |
| Application, first slot | 0x10000, size 0xf0000. It holds a 0x200 header pad, then the image at 0x10200 (0xe5e00 for the application itself) | `pm_static.yml`; the flash area table in `cv1-manufacturing-and-field-recovery.md` |
| Application, second slot | external NOR flash at 0x0, size 0xf0000 | same |
| Network core, first slot | the RAM flash at 0x0, size 0x40000 (the loader copies it to the radio through the PCD area) | same |
| Network core, second slot | external NOR flash at 0xf0000, size 0x40000 | same |
| PCD area | 0x20000000, size 0x2000 | `pm_static.yml` |
| File system and settings | 0xf6000 (0x6000) and 0xfc000 (0x2000), pinned by Omi | `pm_static.yml` |
| Upgrade mode | **overwrite only** (`SB_CONFIG_MCUBOOT_MODE_OVERWRITE_ONLY=y`, `CONFIG_BOOT_UPGRADE_ONLY=y`) | `omi/sysbuild.conf`, `omi/sysbuild/mcuboot.conf`; `cv1-bootloader.md` ("Factory/production MCUboot uses overwrite-only with downgrade prevention. It cannot revert an unconfirmed trial.") |
| Downgrade check | MCUboot **version** check on (`CONFIG_MCUBOOT_DOWNGRADE_PREVENTION=y`), no hardware counter | `omi/sysbuild/mcuboot.conf` |
| Signature | RSA-2048 with MCUboot's public sample key `root-rsa-2048.pem`. SHA-256 of its public key: `fc5701dc6135e1323847bdc40f04d2e5bee5833b23c29f93593d00018cfa9994` | `omi/sysbuild.conf` (`SB_CONFIG_BOOT_SIGNATURE_KEY_FILE`); `cv1-bootloader-policy.json`. The file is byte for byte the sample key of NCS (`bootloader/mcuboot/root-rsa-2048.pem`), checked on 27/11/2026 |
| Sectors | at most 256 per image (`CONFIG_BOOT_MAX_IMG_SECTORS=256`); NOR sector 4096 | `omi/sysbuild/mcuboot.conf` |
| Network core secure boot | b0n is on (`SB_CONFIG_SECURE_BOOT_NETCORE=y`). The key that b0n trusts is **UNCONFIRMED**: Omi sets no key file, so the SDK made one at build time, and no source says which | `omi/sysbuild.conf` |

The map in `boards/omi_cv1/sysbuild/pm_static_stock.yml` has the same flash partitions. It differs only in RAM: a 4 KB retained memory area at 0x2006f000 for the application (the bootloader does not use it). A test compares the two (`tools/check_stock_layout.py`).

### ReSpeaker Clip (nRF5340)

Sources, from Seeed's repository `Seeed-Studio/reSpeaker_Clip` (the west module `modules/respeaker_clip`, commit `11791d079aaf19502696eef904ce21225bebc69c`, 19/11/2026):

* `boards/seeed/clip/pm_static_clip_nrf5340_cpuapp.yml` (the partition map)
* `boards/seeed/clip/Kconfig.sysbuild` (overwrite only, the key, the network core key)
* `boards/seeed/clip/sysbuild/mcuboot.conf` and `mcuboot.overlay` (the bootloader options and the recovery)
* `boards/seeed/clip/sysbuild/root-rsa-2048.pem` and `b0-ecdsa-p256.pem`
* `docs/usb_dfu.md` (the update and the recovery) and `docs/custom_app_guide.md` section 4

| Item | Stock value | Source |
| --- | --- | --- |
| MCUboot | 0x0 to 0x16000 (88 KB) | `pm_static_clip_nrf5340_cpuapp.yml` (`mcuboot`) |
| Application, first slot | 0x16000, size 0xea000 (a 0x200 header pad, the image at 0x16200) | same (`mcuboot_primary`) |
| Application, second slot | external flash at 0x0, size **0xf0000**. This is larger than the first slot. Seeed's own comment: "64KB-aligned, rounded UP from mcuboot_primary" | same (`mcuboot_secondary`) |
| Network core, first slot | the RAM flash at 0x0, size 0x40000 | same (`mcuboot_primary_1`) |
| Network core, second slot | external flash at 0xf0000, size 0x40000 | same (`mcuboot_secondary_1`) |
| File system | external flash from 0x130000, size 0x6d0000 | same (`lfs_storage`) |
| Upgrade mode | **overwrite only** ("Overwrite-only mode (no rollback / no scratch swap)") | `Kconfig.sysbuild` (`MCUBOOT_MODE_OVERWRITE_ONLY`) |
| Downgrade check | none (the MCUboot options do not turn it on) | `sysbuild/mcuboot.conf` |
| Signature | RSA-2048, `root-rsa-2048.pem`, "the public half is baked into the MCUboot on every shipped device". The file is byte for byte MCUboot's public sample key (the same key hash as the CV1), checked on 27/11/2026 | `Kconfig.sysbuild` (`BOOT_SIGNATURE_KEY_FILE`) |
| Network core secure boot | b0n with Seeed's ECDSA P-256 key `b0-ecdsa-p256.pem`, which is in the repository. Seeed made it so that network core updates work across builds | `Kconfig.sysbuild` (`SECURE_BOOT_SIGNING_KEY_FILE`) |
| Sectors | at most 256 per image | `sysbuild/mcuboot.conf` |
| Erase unit of the external flash | **UNCONFIRMED**. Seeed's map comments say "external flash page=64KB". If the flash layout is read in 4 KB sectors, MCUboot refuses the application image because the two slots do not match (section 6) | `pm_static_clip_nrf5340_cpuapp.yml` comments |

The map in `boards/respeaker_clip/sysbuild/pm_static_stock.yml` has Seeed's flash partitions, entry for entry (a test compares them). It adds RAM partitions that Seeed's file does not have: a 4 KB area at 0x2006d000 for the crash note (the bootloader does not use it, `docs/safe-mode.md`), with `sram_primary` cut to end there, and `pcd_sram` and the radio's RAM where they were. 

### What both boards share

* The image header is 0x200 bytes (`--header-size 0x200`, `--pad-header`), the write alignment is 4, and the image has no protected TLV. The slot size given to `imgtool` is the first slot's size (0xf0000 on the CV1, 0xea000 on the Clip). The network core image is signed with `--rom-fixed 0x1008800` for the slot 0x37800 (`tools/bootsim/mfimg.py`).
* **TLVs.** An image carries exactly three: the SHA-256 of the image (0x10), the hash of the public key (0x01) and one RSA-2048 PSS signature (0x20). It has no security counter TLV (0x50), because the stock bootloaders have no counter. `tools/check_stock_layout.py` and `tools/tests/test_update_images.py` check this on the real build output.
* The version in the header is the firmware version (4.0.0). The CV1's bootloader compares versions, so an update must be newer than what runs. 4.0.0 is above the 3.2.0 that the firmware inherits, so it installs on every stock board.

## 2. How an image is built

`tools/mfb cv1` and `tools/mfb clip` do this:

* The sysbuild uses the stock partition map (`pm_static_stock.yml`), overwrite only (`mode_standard.conf`), and the sample key. No hardware counter. The debug port lock of both cores is on (`boards/<dir>/sysbuild/lock.conf`, `docs/firmware-modes.md`).
* The build target is `dfu_application_zip`. It makes `app/zephyr/zephyr.signed.bin`, `signed_by_mcuboot_and_b0_ipc_radio.bin` (the network core) and `dfu_application.zip`. The sysbuild still reads the MCUboot configuration (the signing numbers come from it) but never builds MCUboot or b0n. The build folder has no `mcuboot` image, no `merged.hex` and no bootloader hex file.
* The image has the Bluetooth update door (`app/overlays/update_ble.conf`). It also has the cable door (`app/overlays/update_usb.conf`, SMP over a USB CDC port). Both doors are in the app and use the same gate. Neither writes a boot mode register of the bootloader.

`tools/check_release_config` runs `tools/check_stock_layout.py` on a CV1 or Clip. It fails when a partition is not the stock one, when the image is not signed for overwrite only, when the key is not the sample key, when a counter is on, when a bootloader or a merged hex file is in the folder, or when an image has a TLV that is not in the list above.

## 3. The update path

1. The phone opens the Bluetooth door with a signed `update_mode` command (target `ble`). The SMP service shows for ten minutes (`docs/ota-ble.md`). It needs a paired, encrypted link.
2. The relay uploads the network core image and then the application image with SMP. The image group writes each to its second slot (the external flash).
3. The relay marks both images (`image test` or `image confirm`, the network core image first: NCSDK-34106) and resets the board. **The application refuses both commands unless the cable is in and the cell reads at least 50 percent** (section 4a): the SMP service answers with the code 257 (cable) or 258 (cell).
4. The stock MCUboot finds the marked second slots, checks the signature, erases the first slot and copies the image over it. In overwrite only mode `test` and `confirm` give the same result: the copy is for good.

The simulator proves steps 3 and 4 on both stock layouts with MCUboot's own code (section 7).

## 4. What a bad update does (no rollback)

* A bad update **cannot roll back by itself**. There is no trial boot, no revert and no second copy of the old image. After the copy the old image is gone. An image that is signed, copied and then hangs stays installed. It counts its crashes and starts in safe mode after three, so that a phone can still send a good image (`docs/safe-mode.md`). Safe mode needs the image to start Bluetooth, and it needs the bootloader to leave the note in RAM alone.
* An image that fails the signature check is refused before the copy. The old image keeps running (the simulator checks wrong key, ECDSA key, unsigned, corrupt, cut).
* **The CV1 has a narrow power cut hazard.** The CV1's MCUboot has the version check. A power cut in the first 4 to 20 bytes of the copy leaves a header whose version is still erased, and the loader then treats the new image as older and erases it. No image is left. Omi's own review says the same (`docs/ota-bootstrap-contract.md`, "Copy first 20 bytes"). The simulator reproduces it (`tools/tests/test_update_images.py`, `StockPowerCut`). The Clip's MCUboot has no version check, and finishes the copy after every cut that the simulator tries. A cut at any other point, and every cut that tears a write in half, ends on the new image on both boards.
* The firmware now guards the copy (section 4a). The relay should still tell the person to keep the cable in until the recorder advertises again.

### 4a. The copy guard: the cable in, and the cell at 50 percent or more

**What it protects against.** The CV1 can be left with no image by a power cut early in the overwrite copy, and the only way back is SWD with the case opened. The Clip is safer (its loader finishes the copy after every cut that the simulator tries, and it has USB serial recovery), but the guard costs nothing there, so it is on for both.

**What it does.** A CV1 or Clip image (a build with the Bluetooth update door and the stock bootloader: `CONFIG_MF_UPDATE_COPY_GUARD`, core/mf_update.h) refuses to start the copy unless the cable is in (VBUS) **and** the cell reads at least `MF_UPDATE_COPY_MIN_BATTERY_PCT` (50) percent. The charger does not excuse a low cell. A cell that cannot be read counts as low. It is checked in two places:

| Where | When | What the server sees |
| --- | --- | --- |
| The signed `update_mode` command (`target` `ble`) | Before the SMP service is shown | `{"cmd":"update_mode","note":"refused","reason":"need_cable"}` (show "Plug in the cable to update"), or `"reason":"battery"` (the cable is in, the cell is low: show "Charge the recorder to update") |
| The SMP commands that start the copy, inside the ten minute window: `image state set` (`image test`, `image confirm`) and the OS `reset` | At the moment of the command. The cable is read live from the VBUS register. The cell is the application's reading, at most one second old | The SMP `rc` 257 (cable not in) or 258 (cell below the limit). Uploading an image to the second slot starts nothing, so it is not held back |

The second place matters because the window stays open for ten minutes, and the cable can be pulled after the first check.

**How long the copy takes (an estimate, not a measurement).** Nothing ran on a board. `tools/copy_time` computes the time from the size of the signed images and the flash figures of the nRF5340 family (page erase 85 ms, word write 41 us, the external flash read at 1 MB/s, the signature check twice per image, 40 mA for the whole board). The copy moves only the image, not the whole slot. At the sizes of the builds of 28/11/2026:

| Board | Application image | Radio image | Both images | Charge at 40 mA |
| --- | --- | --- | --- | --- |
| CV1 | 443792 bytes, 15.8 s | 159920 bytes, 9.7 s | 25.6 s | 0.28 mAh |
| Clip | 536260 bytes, 18.9 s | 165884 bytes, 10.0 s | 28.9 s | 0.32 mAh |

Most of it is page erase. The estimate is under a minute with a margin of two, (`tools/copy_time` prints it). A stopwatch reading on a board replaces it. The part that bricks a CV1 is much shorter than the copy: it is the first erase of the first slot (85 ms) and the first words written after it (the first 4 to 20 bytes, section 4). The rest of the copy restarts after a cut (the simulator shows it).

**Why 50 percent.** The copy needs well under 1 mAh, which is under 1 percent of any cell these boards carry, so the charge itself is no reason for a high level. The level is chosen for the reading, not the charge:

* The percent is a model of a cell at rest, from its voltage (`ports/zephyr/mf_power.c`: 3.50 V is 5 percent, 3.70 V is 25, 3.80 V is 50, 3.95 V is 75). With the cable in, the charger lifts the reading by up to about 0.1 V. On that curve 0.1 V is about 25 points. A reading of 50 percent with the cable in is therefore a cell of at least 25 percent (3.70 V) at rest.
* If the cable is pulled in the middle of the copy, a cell at 3.70 V holds the 30 s copy hundreds of times over, and its sag at 40 mA (a few tens of millivolts across the cell's resistance) stays far above the point where the board regulator drops out (about 3.0 V). The application's own power off level is 3.50 V (5 percent, `core/mf_battery_guard.h`), which nothing in the bootloader watches.
* A lower level (30 percent off the charger) would still have worked by the numbers, but it would let a reading with a charger lift of 25 points mean a nearly empty cell. 50 is the simplest round number that survives that error.

The price is that a person with a flat recorder must charge it for a few minutes before the update. That is the right trade for a failure that needs the case opened.

**The risk that remains, plainly.** The guard lowers the chance of a power loss in the copy. It does not remove it. **A power loss during the copy can still brick a CV1** (the cable pulled and the cell failing at once, a loose connector, a cell that reads wrong, a recorder knocked off the cable). The cable must stay in until the recorder advertises again.

### Recovery

| Board | Recovery of a board that does not boot | Source |
| --- | --- | --- |
| CV1 | **None through USB or Bluetooth.** Omi's loader has no serial recovery and no Bluetooth recovery ("No bootstrap fallback, BLE recovery or serial recovery is configured in this loader"). The only way back is an SWD flash, which needs the case open (owner, 27/11/2026) | `docs/ota-bootstrap-contract.md` (Omi) |
| Clip | **USB serial recovery** of Seeed's MCUboot (SMP over a USB CDC port). Hold the user button while the USB cable goes in, or open the port at 1200 baud (needs a running application), or use a software boot mode. Then upload the signed image with `mcumgr`. The recovery works with the case closed. It needs a bootloader that still starts: if the first 88 KB are damaged, only SWD helps, and whether SWD can be reached with the case closed is UNCONFIRMED | `docs/usb_dfu.md` (Seeed); `mcuboot.conf` (`CONFIG_MCUBOOT_SERIAL=y`) |

So the CV1 has the weaker position: a bad update or the narrow power cut hazard needs the case opened. This is the price of a CV1 that needs no cable flash.

## 5. Known risks that no source settles

* **The SD card and the second slot (CV1).** The card and the NOR flash share one SPI bus. Omi reports that its factory 3.0.21 loader can read the second slot wrongly when the card was left powered, and so erase a good image instead of installing it (`docs/cv1-bootloader.md`, "Why the custom main exists"). The Texzel CV1 has no way to change the loader, so this risk is Omi's too. Only a check on a board settles it.
* **The network core key (CV1).** b0n accepts a network core image only when it is signed with the key that was provisioned at the factory. No source says which key that is. A CV1 build signs with the SDK's default key, so the network core update may be refused by b0n. Until a check on a board says otherwise, the relay should install the application image of a CV1 and leave the network core image alone when it is the same version as the one that runs.
* **The Clip's erase unit** (section 1). Decides whether the application image installs.
* **The key of the Clip's network core** is Seeed's, from the repository. It matches a shipped Clip only if Seeed built the shipped image with the same file. A check on a board covers it.

## 6. Why the simulator has two Clip layouts

`clipstock` has the external flash in 64 KB sectors, as Seeed's map comments say. MCUboot's overwrite only mode accepts Seeed's unequal slots (0xea000 and 0xf0000) there, because it does not compare slot sizes in that mode and the sector walk ends on both slots. `clipstock4k` has 4 KB sectors. The walk then ends on different sector counts (234 and 240) and MCUboot refuses the application image with "slots are not compatible". The radio image still installs. A test pins both results. If a check on a board finds 4 KB sectors, a Clip cannot update its application image through Seeed's bootloader. This is the one case where the stock route cannot work on a board. The Clip application would then update only by Seeed's recovery tools, and the owner must decide.

## 7. Tests

* `tools/mfverify update` builds `mfbootsim-cv1stock` and `mfbootsim-clipstock` (MCUboot's real bootutil code, overwrite only, RSA, the stock layouts) and runs the classes `StockImages`, `StockUpdate` and `StockPowerCut` of `tools/tests/test_update_images.py`: the header and TLVs, the same image as the build, no bootloader in the build folder, update with `test` and `perm` marks, no revert, refused images (seven kinds, both images, both boards), the version rule of each board, the 4 KB sector case, a power cut after (nearly) every flash operation then a normal boot, a torn write, and the narrow window on the CV1.
* `tools/tests/test_stock.py` runs `tools/check_release_config` and `tools/check_stock_layout.py` on copies of the real build output with one fault each.
