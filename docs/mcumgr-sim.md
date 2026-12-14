# The update path on native_sim, and on a board

The phone relay installs a firmware image through mcumgr's SMP service (`lib/integrations/Texzel/relay/mcumgr_installer.dart` in the app). The image of the DK1 and DK2 contains no SMP server: they update through the UF2 bootloader. The image of the CV1 and the Clip has an SMP service (hidden at boot, a signed `update_mode` command with target `ble` shows it) and writes the second slot, and the stock MCUboot of the board copies it at the next start (overwrite only: `docs/stock-bootloaders.md`). The gate around it is in `docs/ota-ble.md`. The native_sim run below is the same image group. This page says what can be proven on the host and what waits for a board.

## What runs on the host

`tools/sim_update_test` builds the native_sim image twice with `app/overlays/sim_mcumgr.conf` (version 0.1.0 as the running recorder, 0.2.0 as the payload), wraps the payload with `imgtool`, starts the first on the host and drives it with the `mcumgr` command line tool over UDP on the loopback (SMP port 1337). It needs `~/go/bin/mcumgr`, the NCS Python environment and the west workspace of `docs/building.md`. It takes about three minutes and writes to `~/.cache/mf-build/sim-update`. It is not part of `tools/mfverify`.

The overlay is for this test only. It switches on the SMP server, the image management and OS groups, the UDP transport on Zephyr's native offloaded sockets, and `CONFIG_BOOTLOADER_MCUBOOT` (which the image group needs). The build also passes `-DEXTRA_CFLAGS=-DCONFIG_FLASH_LOAD_OFFSET=0xc000`, because the image group reads that symbol and native_sim does not define it (slot0 starts at 0xc000 in the board's devicetree). No other image reads the overlay and no production size or behaviour changes.

What the run shows, each as a check in the script:

* the SMP server starts inside the application and answers `echo`;
* `image upload` of an imgtool image goes into slot 1 of the flash simulator, through the same SMP image group that a phone uses over Bluetooth;
* `image list` then shows slot 1, version 0.2.0, bootable, with the hash that imgtool wrote into the image;
* uploading the same image again is accepted and changes nothing (the resume rule: the device says how far it holds the image);
* `image test <hash>` marks it pending;
* `reset` ends the simulated recorder (a reboot exits the native_sim process), a restart on the same flash file still lists the image in slot 1 as pending, and the log shows the request "Swap type: test";
* `image erase` removes an image that was never confirmed.

## What it cannot show

* **The Bluetooth transport.** The packets are the same SMP messages, but they cross UDP, not GATT. The service and characteristic UUIDs, the MTU, the notification pacing and the pipeline depth of `mcumgr_flutter` are all still unproven. A real update of a recorder by a phone relay settles it.
* **The swap on the host program itself.** native_sim has no MCUboot of its own. The native_sim image is a test stand in and swaps there with MCUboot's own bootutil code between two runs of the program (`docs/update-tests.md`, and the server's `tests/test_fw_update_flow.py`). The real flash swap stays a board check.
* **Rollback on a board.** CV1 and Clip are overwrite only and cannot roll back at all (`docs/stock-bootloaders.md` section 4).
* **A damaged upload.** The image group stores the bytes it is sent and checks nothing at upload time (a byte changed after signing is accepted and the listed hash stays the one imgtool wrote). The checks that catch damage are the server's sha256 on the image the relay fetches (the relay refuses a corrupted image before it starts) and MCUboot's signature and hash check at the next boot, which refuses the image and keeps the old one. Both now run in the update flow tests (`docs/update-tests.md`).
* **fw_version in the capability record.** The capability record travels over the in memory Bluetooth stand in, which a host tool cannot reach, so the new version is shown by `image list`, not by the next capability read.

## On a board

DK2 (Omi, xiao_ble/nrf52840/sense) and DK1: the board's own bootloader and its update service stay as shipped. Steps for a recorder that already has the Texzel firmware and a phone or computer with Bluetooth:

1. Build the image: `tools/mfb dk2`. The DK2 keeps the UF2 bootloader (no second slot, no MCUboot), so the file the build leaves for it is the UF2 or `zephyr.bin`, not an mcumgr `app_update.bin` (`docs/update-tests.md` section 5).
2. Put it on the server under Devices, Firmware, for the recorder's board and note its sha256.
3. Assign it to the recorder. The holding relay fetches it (progress fetching, installing, rebooting).
4. To do the same by hand without the app: `mcumgr --conntype ble --connstring ctlr_name=hci0,peer_name=<advertised name> image upload app_update.bin`, then `image list`, `image test <hash>`, `reset`.
5. After the reboot the capability record carries the new `fw_version`; `image confirm` (or the firmware confirming itself after a good start) makes it permanent.
6. Rollback check: upload an image that cannot start (a signed image whose application hangs before it confirms), `image test`, `reset`, and after the next reset the recorder must report the old `fw_version` again.
7. Corruption check: change one byte of the file on the server. The relay must refuse it with the checksum message and leave the recorder untouched.
8. Interruption check: take the recorder out of range at about half way. The update ends in `failed` with a reason and can be started again; the old image still runs.

CV1 (omi/nrf5340/cpuapp): MCUboot is built by sysbuild (`boards/omi_cv1/sysbuild`). Use `tools/mfb cv1`, take `zephyr.signed.bin` of the application image and follow steps 2 to 8. The network core is signed with the key named in `docs/signing.md`; an image signed with the debug key is refused by a release board.

Clip (clip/nrf5340/cpuapp): The Clip keeps Seeed's bootloader. The steps are the same, with the open window and the board's `zephyr.signed.bin`. There is no rollback check: the stock bootloader overwrites.
