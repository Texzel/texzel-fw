Packaging and over the air update bundles are NEXT. Scripts: `sync_fixtures.py`, `check_core.cmake`, `check_layout.cmake` (host checks),
`mfw` (west inside the workspace with the right environment), `mfb` (build one image: sim, dk2, dk1, cv1, clip, esp32s3; one mode, one folder per image) and
`apply_patches` with the wrapper `apply_esp_patches` (the ESP32-S3 Bluetooth sleep patch), all idempotent,
`mfdiag` (field diagnostics: check, bundle, verify, report, compare, profile, ppk2, synth; see `tools/fielddiag/README.md`), and `mfb bench-<image>` (the benchmark images, `web/bench/` is their page, `docs/tester-guide.md` the tester's steps).

`bootsim/` (MCUboot's own bootutil code in a flash simulator with the stock bootloader layouts of the CV1 and the Clip: `bootsim/build`, `mfimg.py`), `tests/test_update_images.py` (signed images, refusals, overwrite and power loss; run by `mfverify update`) and `sim_update_images` (the native_sim recorder as 0.1.0 and 0.2.0 for the server's update flow tests). What they prove and what waits for a board: `docs/update-tests.md`.

Update over Bluetooth (`docs/ota-ble.md`): `update_ble <board> <signed image>` (board cv1 or clip) checks the signed image of `mfb` (header, version against the minimum, the slot) and prints the SHA-256 that the signed `update_mode` command carries, then the mcumgr commands. It sends nothing without `--run`. `check_ota_fit.py cv1 clip` checks the signed image against both slots of the build's partition map (`tests/test_ota.py`).
