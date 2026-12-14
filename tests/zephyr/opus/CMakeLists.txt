cmake_minimum_required(VERSION 3.20.0)
set(MF_NO_MAIN ON)

# The microphone plays the shared recording of speech (an absolute path, so the test runs from any directory).
get_filename_component(MF_AUDIO ${CMAKE_CURRENT_LIST_DIR}/../../fixtures/audio/jfk_16k.raw ABSOLUTE)
file(WRITE ${CMAKE_BINARY_DIR}/mf_audio.conf "CONFIG_MF_SIM_AUDIO_PATH=\"${MF_AUDIO}\"\n")
list(APPEND EXTRA_CONF_FILE ${CMAKE_BINARY_DIR}/mf_audio.conf)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(mf_opus_test)

include(${CMAKE_CURRENT_LIST_DIR}/../../../app/mf_sources.cmake)
target_sources(app PRIVATE src/test_opus.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../support)
