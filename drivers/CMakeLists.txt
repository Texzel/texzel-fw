# Texzel out of tree drivers. Built through zephyr/module.yml (cmake: drivers).
zephyr_library()
zephyr_library_include_directories(dmic)

if(CONFIG_DMIC_ESP32_I2S OR CONFIG_DMIC_ESP32_I2S_SIM)
  zephyr_library_sources(dmic/dmic_esp32_i2s_core.c dmic/dmic_esp32_i2s_plan.c)
endif()
zephyr_library_sources_ifdef(CONFIG_DMIC_ESP32_I2S dmic/dmic_esp32_i2s_hw.c dmic/dmic_esp32_i2s.c)
zephyr_library_sources_ifdef(CONFIG_DMIC_ESP32_I2S_SIM dmic/dmic_esp32_i2s_sim.c)

# The ESP32-S3 images report image_sha256 (docs/ota-ble.md): the size of zephyr.bin is written into the tag of ports/zephyr/mf_image_tag.c after the last step that
# writes the file. This module is added before Zephyr reads extra_post_build_commands, and after the SoC's own append (esptool elf2image), so the command runs last.
# The file is a flat image with no header of its own, so the step only changes the 8 bytes of the tag, never the length.
if(CONFIG_SOC_SERIES_ESP32S3 AND CONFIG_BUILD_OUTPUT_BIN AND NOT CONFIG_MCUBOOT AND NOT CONFIG_MF_SIM)
  set_property(GLOBAL APPEND PROPERTY extra_post_build_commands
    COMMAND ${PYTHON_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/../tools/stamp_image_length.py
            ${CMAKE_BINARY_DIR}/zephyr/${KERNEL_BIN_NAME})
endif()

# hal_espressif builds i2s_hal.c only for CONFIG_I2S_ESP32 (the stock I2S driver, which a board using this driver does not enable: the
# controller's node is ours). Without the stock driver this driver compiles the HAL source itself. An upstream version would make
# hal_espressif's condition `CONFIG_I2S_ESP32 OR CONFIG_DMIC_ESP32_I2S`.
if(CONFIG_DMIC_ESP32_I2S AND NOT CONFIG_I2S_ESP32)
  zephyr_library_sources(${ZEPHYR_HAL_ESPRESSIF_MODULE_DIR}/components/hal/i2s_hal.c)
endif()
