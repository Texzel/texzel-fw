# The update gate: Bluetooth update of the CV1 and the Clip

This page says how the application guards an update that comes over Bluetooth through the relay (the phone or the tray). It covers the CV1 and the Clip. They keep the bootloader that the board ships with (`docs/stock-bootloaders.md`). The gate is in our app, because the bootloader checks only the public sample key.

Nothing here has run on a board. The board checks are at the end.

## The signed command

The server sends this, signed with the server key (kid s), through the phone:

    {"cmd":"update_mode","target":"ble","confirmed":true,"sha256":"<64 hex>","min_version":"<optional x.y.z>"}

* `sha256` is required. It is the SHA-256 of the signed image bytes, from offset 0 to the end of the unprotected TLV area. The area ends at: header size + image size + protected TLV size, then the TLV info (magic 0x6907, its length includes its own 4 bytes). Bytes after that (padding of the file) are not hashed. `tools/update_ble` prints this hash for a file.
* `min_version` is optional. It raises the version floor (below).
* The phone key can not send it (reason `role`). A recorder that is not enrolled takes it plain, like every command.

The answer comes before anything happens:

    {"cmd":"update_mode","note":"ack","target":"ble"}
    {"cmd":"update_mode","note":"refused","reason":"no_hash","target":"ble"}

The reasons:

| Reason | Meaning |
|---|---|
| `recording` | A segment is open or a capture runs. |
| `battery` | The cable is in and the cell is under 50 percent, or the cell is unreadable. Show "Charge the recorder to update". |
| `no_usb` | The cable door was asked for (target usb) and the cable is not in. |
| `unsupported` | This image has no such door (the DK1 and DK2 have none). |
| `need_cable` | The copy guard wants the cable in. Show "Plug in the cable to update". |
| `downgrade` | The `min_version` is below the floor that the recorder already keeps. |
| `bad_image` | The `sha256` is not 64 lowercase hex characters. |
| `no_hash` | The command has no `sha256`. |

After an `ack`, the SMP service is in the GATT table for ten minutes. A second command makes it ten minutes again. The recorder keeps recording while the window is open, but it refuses to open it while a segment is open.

## The checks, in order

1. **The signed command.** The signature, the role and the replay rules of `docs/sec10-protocol.md` section 6. Nothing else opens the door.
2. **The link.** Only an authenticated, encrypted bond can use the SMP service (`CONFIG_MCUMGR_TRANSPORT_BT_PERM_RW_AUTHEN`). A request outside the window is refused.
3. **The upload check of the first chunk.** Before one byte is written, the app checks the header magic (0x96f3b83d), then the version against the floor, the minimum (`MF_UPDATE_MIN_VERSION`, 4.0.0) and the running version. A chunk that is no header gives SMP code 260. A version that is too old gives 259.
4. **The copy guard.** The cable must be in and the cell must read 50 percent or more. This is checked at the command and again at `image test`, `image confirm` and `reset`. SMP code 257 (cable) or 258 (cell).
5. **The slot hash check.** Before `image test` or `image confirm`, the app hashes the image in the second slot the same way (offset 0 to the end of the TLV area) and compares it with the `sha256` of the command. If they differ, the app refuses with SMP rc 261, and nothing starts the copy.
6. **The bootloader.** The stock MCUboot checks the sample key signature and (CV1 only) the version, and copies the image over the old one. This is no access control.

## The version floor

The floor is the lowest version that the recorder takes. It is kept in the settings. The app raises it 60 seconds after a start that ran, to the version that runs. The signed `min_version` raises it too. It never goes down. The capability record shows it as `fw_floor` (a string x.y.z, before `fw_version`). The record has no `protection` or `bootloader` field, and the update state is only `kept`.

## What this does not stop

* **A UF2 drag on the DK1 and DK2.** Seeed's bootloader takes any file. Our app does not run.
* **Seeed's USB recovery on the Clip.** Button and cable. It checks only the sample key.
* **A power loss in the copy.** The guard lowers the chance only (`docs/stock-bootloaders.md` section 4a).
* **A person who has the server key.** They can sign a command for any hash.

## The cable door (CV1 and Clip)

The same gate runs on a USB cable. The app has a CDC ACM serial port with the SMP serial transport (`app/overlays/update_usb.conf`, `boards/<dir>/update_usb.overlay`). Every request on it is refused until the server sends the signed command with `"target":"usb"` while the cable is in. That command opens the same ten minute window, with the same hash, floor, upload check and copy guard. The Bluetooth service stays out of the GATT table for a cable window. The window is one flag, so a Bluetooth window also lets a request through on the cable. Send with `tools/update_ble <board> <image> --serial /dev/ttyACM0 --run`. A build with `MF_SERIAL=1` puts the console on the same port and has no cable door.

The window is bound to the door that the signed command named. A Bluetooth window never takes a request on the cable, and a cable window never takes one over Bluetooth. The hook cannot see the transport, so each door is closed at its own transport: the Bluetooth service is out of the GATT table outside a Bluetooth window, and the receiver of the CDC port is off outside a cable window (`ports/zephyr/mf_update_port.c`). The tests check the two directions in the simulator (`test_23`). The receiver switch is not checked on a board (board check 8).

The Clip also has Seeed's own USB recovery in its bootloader (button and cable). That path does not go through our app. It is the only USB route on the Clip that skips our checks, and it stays what the board ships with.

**Is a Clip flashed through that recovery caught by the server? Not today.** The server (`texzel_server/firmware.py`, `on_capability`) reacts to a changed version only while it has an install assigned to that recorder. With no install assigned, a new `fw_version` at the next connect is accepted without an alert. The capability record now carries `image_sha256`, the SHA-256 of the running image over the same bytes as the signed command's hash. The port works it out once at start from the active slot (`mf_update_image_sha256`), so it costs nothing at run time. The DK1 and DK2 report it too, from the linker symbols: the hash covers the flash from `__rom_region_start` for `_flash_used` bytes, which is the content of `zephyr.bin` (the payload of the UF2 file). So a UF2 drag changes the value, and the server compares it with the SHA-256 of the `zephyr.bin` it approved. The hash of a DK takes one pass over about 500 KB at start. **The ESP32-S3 boards report it too, from a length that the build writes into the image.** Their `zephyr.bin` is one flat file: a 2nd stage bootloader image (an ESP image with a header and 4 segments), padding, and then the application as a raw binary at flash offset 0x20000 (the `image-0` partition). Nothing in the file says where it ends: the application has no ESP image header and no appended digest (`hash_appended` is 0), and no linker symbol gives its end on the Xtensa build. The server hashes the whole file that the owner uploads, so the firmware has to hash the same bytes: the flash from offset 0 for the size of the file. The size is stored in a 16 byte tag (`mf_image_tag`, `ports/zephyr/mf_image_tag.c`) in the read only data of the application: the magic `MFIMGLEN`, the length as a little endian number, and the length inverted, so that an unstamped tag (all ones in the ELF) is not taken for a length. `tools/stamp_image_length.py` runs as the last step of the build (`drivers/CMakeLists.txt`, after `esptool elf2image`) and writes the size of the finished `zephyr.bin` into the tag. It changes those 8 bytes and nothing else, so the file does not grow. It finds the tag by its magic and refuses a file that has the magic not exactly once, or that has it inside a segment of the ESP image at the start of the file, because esptool has put a checksum over those segments and the ROM checks it. That is why the tag is `const` and not `volatile`: a `const volatile` object ends up in `.data`, which is one of those segments. At start the port reads the tag, checks it (`mf_image_tag_valid`: the inverse matches and the length is between 4096 bytes and the size of the flash), and hashes the flash from offset 0 for `length` bytes with the same core routine that the other boards use (`mf_update_flat_sha256`, 256 bytes per read). A build that was not stamped, or a flash that holds less than the tag says, reports no hash and the field stays out of the capability record, as before. The host test `tools/tests/test_image_tag.py` builds a sample image with the layout of a real `zephyr.bin`, stamps it, runs a host build of the routine (`tests/flat_hash.c`, the same core code) and compares its answer with `hashlib.sha256` over the whole file, which is what `texzel_server/firmware.py` stores for an upload. With the field present, a different image with the same version is visible on these boards too. The server side is to compare it with the hash it approved and to alert when `fw_version` or `image_sha256` changes with no assigned install. Two things still need a board: that the hash a real XIAO ESP32S3 reports at connect equals `sha256sum` of the `zephyr.bin` it was flashed from, and how long the pass over about 650 KB of flash takes at start (it is one pass, as on the DK1 and DK2, and the watchdog and the first advertisement must not wait for it). The CV1 has no such path in its stock bootloader that we know of, so on the CV1 the cable door is the only USB route that does not need a probe.

## The DK1 and DK2 over Bluetooth: not built, and why

The first design was: the app takes the image over SMP into a staging area, checks the hash and floor, then hands it to the stock bootloader. This does not work on these boards.

* **No room.** The application area is 0xC5000 bytes (806,912). The DK2 image is about 507,500 bytes. The running image and a staged copy need about 1,015,000 bytes. There is no second slot and no external flash on the board.
* **No hand off.** Seeed's bootloader (Adafruit nRF52) has no copy from a staging area. Its only copy path is the UF2 file on USB. Its only Bluetooth path is its own Nordic DFU mode: the app sets the boot register and restarts, and the bootloader then takes the image over Bluetooth. That mode does not run our app, so our gate (hash, floor) would not run. It has no key check, so any phone in range could write an image while it advertises.

So USB with a UF2 file stays the DK route. The owner accepted this.

## The tool

`tools/update_ble <board> <signed image>` (board cv1 or clip) checks the file the same way and prints the hash, the length of the signed part and the mcumgr commands: `image upload`, then `image test <hash>`, then `reset`. It sends nothing unless you add `--run` and `--peer NAME`. It refuses a bad magic, a version below the minimum, the floor (`--floor`) or the running version (`--running`), a wrong board, and a file that is too large. It holds no key. `tools/check_ota_fit.py cv1 clip` checks that the signed image fits both slots of the build with headroom. `tools/tests/test_ota.py` runs these checks.

## Board checks the owner must do

1. The SMP service is not in a scan after boot. It appears after the signed command. An unbonded phone is refused. It is gone after ten minutes.
2. An upload to the second slot works. `image test` with the right hash starts the copy. A changed hash gives rc 261 and the old image keeps running.
3. An image below the minimum, and one below the floor, are refused before a byte is written.
4. The copy guard: with no cable, rc 257. With the cable in and the cell under 50 percent, rc 258.
5. The stock bootloader copies the image and the app starts. Time the copy with a stopwatch.
6. The floor rises 60 seconds after a good start, and `fw_floor` in the capability record shows it. After an update, the recorder is still enrolled and old sealed audio still opens.
7. With the debug port lock on, the stock bootloader still starts (`docs/firmware-modes.md`).
8. Cable door: the serial port shows up when the cable is in. Every request is refused before the signed `update_mode` usb command (try `mcumgr ... image list`). After it, the upload and `image test` work, and the same refusals as above hold (rc 259, 260, 261). Check that a Bluetooth scan does not show the SMP service during a cable window.
9. Clip only: Seeed's USB recovery still works with the lock on, and the Clip's external flash sectors are 64 KB (`docs/stock-bootloaders.md` section 6).
