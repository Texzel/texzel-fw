# ports/zephyr

The six interfaces of `hal/mf_hal.h` for Zephyr, used by every Nordic board and by the ESP32 S3 on upstream Zephyr.

| Interface | On a board | On native_sim (`sim/`) |
| --- | --- | --- |
| Storage | `disk_access` (SD over SPI) | a file, `--card=<path>` |
| Audio | DMIC API (PDM) | a recording, `--audio=<path>` |
| BLE | GATT service with the final UUIDs (`core/mf_gatt.h`): command, event and data characteristics | in memory, with test hooks |
| Clock | kernel clock | the same |
| Power | ADC divider and a battery curve, or the nPM1300 charger (Clip) | a settable level |
| Indicators | GPIO LED and haptic pulses | counted pulses |
| Settings (optional) | Zephyr settings over NVS (`mf_kv.c`) | the same, in the simulated flash |

Which pins a board uses comes from its `/zephyr,user` devicetree node (`boards/<dir>/mf.overlay`). The core is compiled into the
application with `-Werror`. Opus comes from the Clip module (`CONFIG_MF_ENCODER_OPUS`) on every Nordic board, and as the same sources
built for the host on native_sim and for the ESP32 S3 (`CONFIG_MF_OPUS_XTENSA`).
Tests: `tests/zephyr/port` (one interface at a time) and `tests/zephyr/app` (the whole application), see `docs/building.md`.
