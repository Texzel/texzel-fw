# The portable core and the Zephyr port of the six interfaces, added to the application target by app/CMakeLists.txt.
get_filename_component(MF_ROOT ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)

# core/ is plain C: nothing Zephyr is included there. It is compiled with the same warnings as the host build, and they are errors.
file(GLOB MF_CORE_SOURCES CONFIGURE_DEPENDS ${MF_ROOT}/core/*.c)
target_sources(app PRIVATE ${MF_CORE_SOURCES})
set_source_files_properties(${MF_CORE_SOURCES} TARGET_DIRECTORY app PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wshadow;-Wpedantic;-Werror")
zephyr_include_directories(${MF_ROOT}/core ${MF_ROOT}/hal ${CMAKE_CURRENT_LIST_DIR})

# ESP32-S3 modem sleep: upstream hard codes the controller's sleep mode to 0. The image must not silently build without sleep, so
# configuring stops when the patch is missing (the compile checks in mf_ble_gatt.c then confirm the values the controller really gets).
if(CONFIG_ESP32_BT_CTLR_SLEEP_MODE_1 AND ZEPHYR_HAL_ESPRESSIF_MODULE_DIR)
  set(MF_ESP_BT_H ${ZEPHYR_HAL_ESPRESSIF_MODULE_DIR}/zephyr/esp32s3/include/bt/esp_bt.h)
  file(READ ${MF_ESP_BT_H} MF_ESP_BT_TEXT)
  if(MF_ESP_BT_TEXT MATCHES "#define CONFIG_ESP32_BT_CTLR_SLEEP_MODE_EFF 0" AND NOT MF_ESP_BT_TEXT MATCHES "ifdef CONFIG_ESP32_BT_CTLR_SLEEP_MODE_1")
    message(FATAL_ERROR "hal_espressif still hard codes the Bluetooth sleep mode to 0 (${MF_ESP_BT_H}). Run tools/apply_esp_patches "
                        "(tools/mfw update does it), or set CONFIG_ESP32_BT_CTLR_SLEEP_MODE_1=n to build without modem sleep.")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MF_ESP_BT_H})
endif()

# The SD card's reply to CMD12 (stop a multiple block read) can start partway through a byte, and Zephyr's sdhc_spi misses it: every multiple
# block read fails. The driver is patched (patches/zephyr/, tools/apply_zephyr_patches); an image without the fix does not build.
if(CONFIG_SPI_SDHC AND ZEPHYR_BASE)
  set(MF_SDHC_SPI_C ${ZEPHYR_BASE}/drivers/sdhc/sdhc_spi.c)
  file(READ ${MF_SDHC_SPI_C} MF_SDHC_SPI_TEXT)
  if(NOT MF_SDHC_SPI_TEXT MATCHES "sdhc_spi_unshift_r1")
    message(FATAL_ERROR "Zephyr's sdhc_spi driver has no CMD12 fix (${MF_SDHC_SPI_C}). Run tools/apply_zephyr_patches (tools/apply_zephyr_patches esp "
                        "for the ESP32-S3 workspace; tools/mfw update does it).")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MF_SDHC_SPI_C})
endif()

# When the HCI driver fails a send, the host of Zephyr 4.3 disconnected inline, waited on itself and asserted (a reboot in the middle of a recording
# with CONFIG_ASSERT=y). Zephyr 4.4 has the fix and patches/zephyr/0002 backports it; an image on a host without it does not build.
if(CONFIG_BT AND NOT CONFIG_MF_SIM AND NOT MF_BENCH AND ZEPHYR_BASE)
  set(MF_CONN_H ${ZEPHYR_BASE}/subsys/bluetooth/host/conn_internal.h)
  file(READ ${MF_CONN_H} MF_CONN_TEXT)
  if(NOT MF_CONN_TEXT MATCHES "BT_CONN_TX_FAILED")
    message(FATAL_ERROR "Zephyr's Bluetooth host has no fix for a failed HCI send (${MF_CONN_H}). Run tools/apply_zephyr_patches "
                        "(tools/apply_zephyr_patches esp for the ESP32-S3 workspace; tools/mfw update does it).")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MF_CONN_H})
endif()

target_sources(app PRIVATE mf_clock.c mf_wake.c)
if(NOT CONFIG_MF_SIM)
  target_sources(app PRIVATE mf_wd_audio.c)
endif()
# The benchmark image (bench/) fills the interfaces itself and brings its own Bluetooth service: it sets MF_BENCH before including this.
if(NOT MF_BENCH)
  target_sources(app PRIVATE mf_hal_init.c)
endif()
target_sources_ifdef(CONFIG_MF_SETTINGS app PRIVATE mf_kv.c)
target_sources_ifdef(CONFIG_MF_SEAL app PRIVATE mf_crypto_psa.c)
if(NOT CONFIG_MF_SIM)
  target_sources(app PRIVATE mf_update_port.c mf_boot_port.c mf_wdt.c)
  # the upload check hook reads struct img_mgmt_upload_req, which img_mgmt.h declares with MCUboot's image header (bootutil/image.h)
  if(CONFIG_MF_UPDATE_BLE)
    if(NOT ZEPHYR_MCUBOOT_MODULE_DIR)
      set(ZEPHYR_MCUBOOT_MODULE_DIR "${ZEPHYR_BASE}/../bootloader/mcuboot")
    endif()
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/mf_update_port.c" TARGET_DIRECTORY app PROPERTIES INCLUDE_DIRECTORIES "${ZEPHYR_MCUBOOT_MODULE_DIR}/boot/bootutil/include;${ZEPHYR_MCUBOOT_MODULE_DIR}/boot/zephyr/include")
  endif()
endif()
target_sources_ifdef(CONFIG_MF_ENROLL_SERIAL app PRIVATE mf_enroll_serial.c)
# The length tag of the ESP32-S3 images (stamped by tools/stamp_image_length.py, see drivers/CMakeLists.txt)
target_sources_ifdef(CONFIG_SOC_SERIES_ESP32S3 app PRIVATE mf_image_tag.c)

if(CONFIG_MF_SIM)
  target_sources(app PRIVATE
    sim/mf_sim_storage.c
    sim/mf_sim_audio.c
    sim/mf_sim_ble.c
    sim/mf_sim_board.c
    sim/mf_sim_wdt.c
  )
  zephyr_include_directories(${CMAKE_CURRENT_LIST_DIR}/sim)
  # The host side (files) is built by the native simulator runner with the host's C library, as Zephyr's flash simulator does.
  target_sources(native_simulator INTERFACE ${CMAKE_CURRENT_LIST_DIR}/sim/mf_sim_host.c)
else()
  target_sources(app PRIVATE
    mf_storage_disk.c
    mf_audio_dmic.c
    mf_power.c
    mf_indicators.c
    mf_motion_lsm6.c
  )
  if(CONFIG_MF_CUE_TONE)
    target_sources(app PRIVATE mf_tone_i2s.c)
  endif()
  if(CONFIG_BT AND NOT MF_BENCH)
    target_sources(app PRIVATE mf_ble_gatt.c)
  endif()
  if(CONFIG_MF_DIAG_GATT AND NOT MF_BENCH)
    target_sources(app PRIVATE mf_diag_gatt.c)
  endif()
endif()

if(CONFIG_MF_OPUS_HOST OR CONFIG_MF_OPUS_XTENSA)
  # Opus for the computer and for the ESP32-S3: the module's own source list (its CMakeLists.txt, so the two cannot drift), its own options,
  # and none of the ARM ones. The module's `-DFIXED_POINT=0` defines the macro, which Opus tests with #ifdef: it is a fixed point build, as on
  # the boards. The ESP32-S3 workspace has no such module: tools/mfb gives the directory of the NCS workspace's copy in MF_OPUS_SRC.
  if(DEFINED MF_OPUS_SRC)
    set(OPUS_DIR ${MF_OPUS_SRC})
  elseif(DEFINED ENV{MF_OPUS_SRC})
    set(OPUS_DIR $ENV{MF_OPUS_SRC})
  else()
    set(OPUS_DIR ${ZEPHYR_RESPEAKER_CLIP_MODULE_DIR}/lib/opus)
  endif()
  if(NOT EXISTS ${OPUS_DIR}/CMakeLists.txt)
    message(FATAL_ERROR "Opus sources not found in '${OPUS_DIR}'. In a workspace without the reSpeaker_Clip module set MF_OPUS_SRC to its "
                        "lib/opus directory (tools/mfb does, from MF_OPUS_SRC or ~/ncs/mf-ws335), or set CONFIG_MF_ENCODER_OPUS=n.")
  endif()
  file(READ ${OPUS_DIR}/CMakeLists.txt OPUS_CMAKE)
  string(REGEX MATCHALL "opus/[A-Za-z0-9_/]+\\.c" OPUS_SOURCES "${OPUS_CMAKE}")
  list(FILTER OPUS_SOURCES EXCLUDE REGEX "/arm/")
  add_library(mf_opus_host STATIC)
  foreach(src ${OPUS_SOURCES})
    target_sources(mf_opus_host PRIVATE ${OPUS_DIR}/${src})
  endforeach()
  target_include_directories(mf_opus_host PRIVATE ${OPUS_DIR}/opus/include ${OPUS_DIR}/opus/src ${OPUS_DIR}/opus/celt ${OPUS_DIR}/opus/silk
                                                  ${OPUS_DIR}/opus/silk/fixed ${OPUS_DIR}/opus/celt/arm ${OPUS_DIR}/opus/silk/arm ${OPUS_DIR}/opus)
  target_compile_definitions(mf_opus_host PRIVATE OPUS_BUILD CUSTOM_SUPPORT USE_ALLOCA=1 VAR_ARRAYS=0 NONTHREADSAFE_PSEUDOSTACK=0 FIXED_POINT=0
                                                  FLOAT=1 ALLOW_ALLOCA=1 DISABLE_FLOAT_API=0 HAVE_LRINTF=1)
  # Third party code: the warnings of the Zephyr build (double promotion and the like, an error under Twister) are not ours to fix
  target_compile_options(mf_opus_host PRIVATE -Os -w)
  target_link_libraries(mf_opus_host PRIVATE zephyr_interface)
  zephyr_include_directories(${OPUS_DIR}/opus/include)
  target_link_libraries(app PRIVATE mf_opus_host)         # the native link resolves archives in order: the application must come first
endif()

if(CONFIG_MF_FUEL_GAUGE)
  # Seeed's profile of the Clip's cell: only this file sees the module's directory, which also holds headers of Seeed's application
  target_sources(app PRIVATE mf_fuel_gauge.c)
  set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/mf_fuel_gauge.c TARGET_DIRECTORY app PROPERTIES
    COMPILE_OPTIONS "-I${ZEPHYR_RESPEAKER_CLIP_MODULE_DIR}/applications/clip/src")
endif()

target_sources_ifdef(CONFIG_MF_ENCODER_OPUS app PRIVATE mf_encoder_opus.c)
if(NOT CONFIG_MF_ENCODER_OPUS)
  target_sources(app PRIVATE mf_encoder_stub.c)
endif()
