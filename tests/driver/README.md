# Driver register tests

Host tests of the ESP32-S3 audio driver's register layer (`drivers/dmic/dmic_esp32_i2s_hw.c` and `dmic_esp32_i2s_plan.c`). No Zephyr and no
board: the layer is plain C over hal_espressif's `i2s_hal` and `i2s_ll` headers.

    cmake -S tests/driver -B ~/.cache/mf-build/driver -G Ninja [-DMF_IDF_SRC=~/.cache/esp-idf-ref]
    cmake --build ~/.cache/mf-build/driver
    ctest --test-dir ~/.cache/mf-build/driver --output-on-failure

## How the comparison works

1. The I2S0 and I2S1 register pages are ordinary memory, write protected (`register_log.c`). Every store to them faults once, a handler
   records the offset and the value written, and the store goes on (single step). The result is the ordered list of register writes.
2. `idf_record` runs ESP-IDF v5.1.6's own driver and HAL (`i2s_common.c`, `i2s_pdm.c`, `i2s_std.c`, `i2s_hal.c`, unmodified, with stubs
   for FreeRTOS, the pin matrix, GDMA and the clock gate in `idf_stubs.c` and `shim/`) through its public API (`i2s_new_channel`,
   `i2s_channel_init_pdm_rx_mode` or `init_std_mode`, `i2s_channel_enable`, `disable`, `del_channel`) for 15 configurations
   (`cases.c`), and writes what it did to `tests/fixtures/esp32_i2s/<case>.log`.
3. `test_register_sequences` runs our layer for the same configurations and compares the lists store by store. A difference prints the
   first store that differs, with the register name from `register_log.c`.
4. With `-DMF_IDF_SRC`, `against_idf` records ESP-IDF again into the build directory first and compares with that, so the checked in
   recordings cannot drift from the source they came from. `test_plan` checks the clock plan and the DMA buffer size against numbers worked
   out by hand.

The 15 configurations: PDM at 16 kHz (left slot, right slot, down sampling by 16, crystal clock, 20 ms and 131 ms blocks, stereo), PDM at
8 kHz, I2S at 16 kHz with 32 bit data in 32 bit slots (left, right, stereo, left justified, crystal clock), 16 bit data in 32 and in 16 bit
slots, and I2S at 48 kHz.

## What it does not cover

* The pin matrix, the peripheral clock gate (SYSTEM registers) and the GDMA channel are not I2S registers and are stubbed on both sides.
* A register write that has no effect in hardware order terms (the value is the same) is still compared as a store.
* It checks that we write what ESP-IDF writes, not that the result is right. That needs a board (waiting on hardware).

## The ESP-IDF source

Read only, v5.1.6, a sparse checkout under `~/.cache/esp-idf-ref` (components `driver`, `hal`, `soc`, `esp_common`, `esp_hw_support`,
`esp_system`, `esp_rom`, `freertos`). It is never copied into this repository; only the recorded sequences are. hal_espressif's HAL is the
one our layer builds against, since that is what the Zephyr image compiles: see `drivers/dmic/README.md` for how the two relate.
Re-recording after a change of reference: `idf_record` (writes to `tests/fixtures/esp32_i2s/`), then review the diff of the logs.

## Platform

x86-64 Linux (the single step uses the trap flag). On anything else the tests print a message and exit 77, which ctest reports as skipped.
