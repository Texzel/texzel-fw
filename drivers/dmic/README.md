# ESP32-S3 audio driver for Zephyr

A DMIC driver for the ESP32-S3 I2S controller, receive only: a PDM microphone or an I2S microphone. Upstream Zephyr 4.3 has no PDM
receiver for this chip and no DMIC driver for it (`boards/xiao_esp32s3/README.md` has the finding), so this module carries one.

| Part | File |
|---|---|
| Devicetree binding | `dts/bindings/audio/texzel,esp32-i2s-dmic.yaml` (real), `texzel,dmic-sim.yaml` (native_sim), `texzel,dmic-common.yaml` (shared properties) |
| Clocks and DMA buffer size | `dmic_esp32_i2s_plan.[ch]`, plain C, ESP-IDF's formulas |
| Register writes | `dmic_esp32_i2s_hw.[ch]`, plain C over hal_espressif's `i2s_hal` and `i2s_ll`, in ESP-IDF's order |
| DMIC API, request check, blocks of PCM | `dmic_esp32_i2s_core.[ch]` |
| Clock gate, pins, GDMA channel, glue | `dmic_esp32_i2s.c` |
| native_sim stand in (timer and recorded DMA buffers) | `dmic_esp32_i2s_sim.[ch]` |

## Modes

* `mode = "pdm"`: the receiver drives the PDM clock (64 times the sample rate, 128 times with `pdm-downsample = <16>`) and its hardware
  filter delivers 16 bit samples. One slot is read (`mic-slot`) or both.
* `mode = "i2s"`: the receiver is the bit clock and word select master (Philips or left justified), 16 or 32 bit words. A 24 bit microphone
  fills the top of a 32 bit word, and the driver keeps the top 16 bits as PCM.

The application asks for 16 bit PCM through `dmic_configure()` (one stream, one or two channels, a block of one DMA buffer). The
microphone's slot comes from devicetree, not from the channel map, because it is wiring.

## Using it on a board

The controller's node is taken from the stock I2S driver by overriding its compatible, and the board names it `dmic0`
(`boards/esp32s3_i2s/mf.overlay`, `boards/esp32s3_pdm/mf.overlay`). The module is added to the ESP workspace by `tools/mfb` through
`ZEPHYR_EXTRA_MODULES`. `CONFIG_AUDIO_DMIC=y` and `CONFIG_DMA=y` are the only options a board sets.

hal_espressif builds `i2s_hal.c` only with `CONFIG_I2S_ESP32` (the stock driver). This driver compiles that file itself when the stock one is
off (`drivers/CMakeLists.txt`). An upstream version would widen the condition in hal_espressif instead.

## Upstreaming

The binding has no Texzel specific behaviour except the vendor prefix, the sim half and the way the register layer is kept apart. To
propose it to Zephyr: rename the compatible to `espressif,esp32-i2s-dmic`, drop the sim files and keep the plan and register files, which
carry no Zephyr include. Open points before that: the ring of descriptors (below), and where hal_espressif should build `i2s_hal.c`.

## Reference and its version

The register order is ESP-IDF's `components/driver/i2s` (`i2s_pdm.c`, `i2s_std.c`, `i2s_common.c`) at **v5.1.6**. That is the version
whose HAL matches the one west fetches as `hal_espressif` for Zephyr 4.3.2: the checkout's `hal/i2s_hal.c` and `hal/include/hal/i2s_ll.h`
carry the same I2S code as v5.1.6 (the version header says 5.1.6). It is not byte identical: hal_espressif adds `I2S_CLK_SRC_PLL_240M`
and `I2S_LL_CLK_FRAC_DIV_N_MAX`. Neither is used here, so the v5.1.6 driver is a valid reference. The ESP-IDF source is read only and is
fetched into `~/.cache/esp-idf-ref` (sparse checkout, never committed). `tests/driver/README.md` has the comparison.

## Power: ESP-IDF settings mapped to Zephyr

The driver itself holds the controller powered only while the microphone runs: START opens the peripheral clock and programs every
register, STOP closes the clock (ESP-IDF's `i2s_platform_acquire_occupation` and `release` do the same bookkeeping). The rest of the power
story is the SoC's, and several ESP-IDF settings have no Zephyr counterpart yet. Nothing below was measured: all current figures are waiting
on hardware.

| ESP-IDF | Zephyr 4.3.2 equivalent | Gap |
|---|---|---|
| `CONFIG_PM_ENABLE` and `esp_pm_configure(light_sleep_enable = true)` | `CONFIG_PM=y`. The S3's devicetree has `light_sleep` (power state `standby`, 200 us minimum residency, 133 us exit) and `deep_sleep` (`soft-off`) | Zephyr's S3 `pm_state_set()` runs `waiti`; `esp_light_sleep_start()` is called after exit, which is not ESP-IDF's order (the sleep call happens before the wake). Whether the SoC reaches the light sleep current this way is unproven: needs a current measurement. the ESP32-S3 boards set `CONFIG_PM=y`, and the lock below keeps standby away while the receiver runs or the radio is up |
| `CONFIG_BT_CTRL_MODEM_SLEEP` (the controller sleeps between connection events) | None. `hci_esp32.c` initialises the controller with `BT_CONTROLLER_INIT_CONFIG_DEFAULT()` and no Kconfig option selects a sleep mode or a low power clock | Hard gap: modem sleep cannot be chosen from the Zephyr configuration. Fix is a patch to `hci_esp32.c` or a Zephyr option; without it the radio stays up between events |
| `CONFIG_FREERTOS_USE_TICKLESS_IDLE` | `CONFIG_TICKLESS_KERNEL` (already on for ESP32 S3) | The application polls every 5 ms (`app/src/main.c`), which wakes the SoC 200 times a second and defeats tickless idle and any light sleep. Fix is event driven wake (a semaphore from the DMA callback and the Bluetooth thread) instead of polling: a change to the application, not done here |
| `CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP`, `CONFIG_PM_POWER_DOWN_TAGMEM_IN_LIGHT_SLEEP` | None | Zephyr offers no per domain sleep options for the S3; `esp_sleep_pd_config()` can be called by hand (not done) |
| Peripheral clock gating (`periph_module_enable` and `disable`) | `clock_control_on` and `clock_control_off` on `ESP32_I2S0_MODULE` | None. The driver gates at START and STOP. The peripheral resets when its clock is off, so every START reprograms the registers (tested: `tests/driver`, the recorded sequence covers acquire to release) |
| `CONFIG_PM_SLP_IRAM_OPT` and flash power down in sleep | None | Not available in Zephyr 4.3.2 |
| DMA buffer sizing (`dma_desc_num`, `dma_frame_num`) | `CONFIG_DMIC_ESP32_I2S_DMA_BUFFER_BYTES` (two buffers). The application's block is one buffer, 20 ms | Gap in shape: ESP-IDF chains N descriptors in a ring that the hardware walks without the CPU. Zephyr's GDMA driver builds a linear list that ends, so each buffer ends in an interrupt that reloads the channel. Bigger blocks mean fewer wakes (a 120 ms block is 6 times fewer) but delay the first byte and need more RAM. The restart takes a few microseconds, during which the receiver's FIFO holds the samples; if the interrupt is ever late by more than the FIFO depth, samples are lost. Not measured |
| PDM clock source `PLL_F160M` against `XTAL` | `clock-source = "xtal"` in the binding (the plan accepts it, tested) | XTAL cannot make every rate; the driver refuses a rate it cannot divide to. The PLL stays powered while the microphone runs on `pll` |
| `esp_pm_lock` (keep the APB or PLL clock while a peripheral runs) | `pm_policy_state_lock_get()` | Done: the core (`dmic_esp32_i2s_core.c`) takes `pm_policy_state_lock_get(PM_STATE_STANDBY, PM_ALL_SUBSTATES)` before the backend starts and gives it back after it stopped, and gives it back when START fails. Tested on native_sim (`tests/zephyr/dmic`, `esp32_dmic_sim_pm_locked`). Whether Zephyr's `pm_state_set()` (it runs `waiti`, and calls `esp_light_sleep_start()` only on exit) really reaches the light sleep current needs hardware. The lock means the microphone's run excludes light sleep entirely: the saving is in the time the microphone is off, which an always on recorder never has, so measure before expecting much |

What waits on hardware: measure the average current with the image idle, advertising, recording to the card and uploading, with
`CONFIG_PM=y` and without (the board READMEs list the steps). The loop is event driven, the controller has modem sleep, and `CONFIG_PM` is on with the lock.
