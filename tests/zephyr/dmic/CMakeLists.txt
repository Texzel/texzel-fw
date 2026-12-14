cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(mf_dmic_test)

get_filename_component(MF_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)

# The audio path as the application has it (ports/zephyr/mf_audio_dmic.c, the DMIC API, the speech detector), on the native_sim stand in of
# the ESP32-S3 driver (drivers/dmic). It plays DMA buffers recorded for a PDM microphone or an I2S microphone (tests/fixtures/audio).
target_sources(app PRIVATE src/test_dmic.c ${MF_ROOT}/ports/zephyr/mf_audio_dmic.c ${MF_ROOT}/ports/zephyr/mf_wake.c ${MF_ROOT}/ports/zephyr/mf_wd_audio.c ${MF_ROOT}/core/mf_vad.c ${MF_ROOT}/core/mf_gap.c)
target_include_directories(app PRIVATE ${MF_ROOT}/core ${MF_ROOT}/hal ${MF_ROOT}/ports/zephyr ${MF_ROOT}/drivers/dmic)

if(CONFIG_TEST_DMIC_I2S)
  set(FIXTURE ${MF_ROOT}/tests/fixtures/audio/jfk_dma_i2s_16k_32.raw)
else()
  set(FIXTURE ${MF_ROOT}/tests/fixtures/audio/jfk_dma_pdm_16k.raw)
endif()
generate_inc_file_for_target(app ${FIXTURE} ${ZEPHYR_BINARY_DIR}/include/generated/dma_fixture.inc)
