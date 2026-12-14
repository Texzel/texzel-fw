# Licences of what the firmware links or builds

Checked 24/11/2026. Nothing listed here is copied into this repository except where a row says so; the third party code comes in through the west workspaces (`west.yml`).

Update: the firmware is licensed under the Apache License 2.0 (`LICENSE`). Because it is not AGPL, the Nordic and Espressif binary libraries need no extra permission to be linked. The notices that go with binary images are in `THIRD_PARTY_NOTICES.md`, and every credit is in `CREDITS.md`.

| Component | Where it comes from | Licence | What it means for us |
| --- | --- | --- | --- |
| nRF Fuel Gauge library (`nrfxlib/nrf_fuel_gauge`, binary `libnrf_fuel_gauge.a`) | the nRF Connect SDK v3.3.0 workspace | LicenseRef-Nordic-5-Clause (`nrfxlib/LICENSE`) | Binary form may be embedded into a product that carries a Nordic integrated circuit and its updates without reproducing the notice; **clause 4: the software must only be used with a Nordic integrated circuit**; clause 5: no reverse engineering, decompiling, modifying or disassembling. The Clip's nRF5340 is a Nordic circuit, so the Clip image may link it. It is linked into no other image |
| Seeed's profile of the Clip's cell (`battery_model.inc`, from `applications/clip/src/` in the reSpeaker_Clip module) | the same module, included at build time, not copied | the file's own header says LicenseRef-Nordic-5-Clause (Nordic's model format); the module is Apache 2.0 | The same restrictions as the library. Not copied into this repository, so no notice has to be carried here |
| reSpeaker_Clip module (board files, Opus 1.6.1 sources, MCUboot patches' base) | `west.yml`, tag v0.1.5 | Apache 2.0 (the module), Opus is BSD 3 clause | Opus is built from the module's sources for every board |
| Unity (host tests) | `tests/unity/` | MIT | |
| hal_espressif and its Bluetooth controller blob | the ESP workspace | not reviewed (see the module's own licence files) | |


## The fuel gauge test and clause 4

Nordic's library is used only inside the Clip image, on its nRF5340, which is what the licence allows. No test builds or runs it: `tests/zephyr/fuelgauge` compiles our wrapper (`ports/zephyr/mf_fuel_gauge.c`) against a stand in for the library's API written for the test (`stub/`, no Nordic code, header text or data, and not Seeed's cell profile either) and runs on native_sim. An earlier version ran the library on `qemu_cortex_m3`; it was removed on the owner's instruction as the conservative reading of clause 4. That a model follows a real cell can only be checked on the board (the discharge test in `boards/respeaker_clip/README.md`).
