cmake_minimum_required(VERSION 3.20.0)

# The benchmark image: a standalone firmware per board. It uses the port's microphone, card, battery, button and encoder, but not
# the relay application or the relay's Bluetooth service. Build it with tools/mfb bench-<board> (docs/building.md).
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(texzel_bench)

get_filename_component(MF_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
set(MF_BENCH ON)
add_subdirectory(${MF_ROOT}/ports/zephyr ${CMAKE_CURRENT_BINARY_DIR}/mf)
include(${MF_ROOT}/app/mf_model.cmake)

file(GLOB MFB_CORE_SOURCES CONFIGURE_DEPENDS ${MF_ROOT}/bench/core/*.c)
target_sources(app PRIVATE ${MFB_CORE_SOURCES} ${MF_ROOT}/bench/src/mfb.c)
set_source_files_properties(${MFB_CORE_SOURCES} TARGET_DIRECTORY app PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wshadow;-Wpedantic;-Werror")
target_include_directories(app PRIVATE ${MF_ROOT}/bench/core)
target_link_libraries(app PRIVATE m)
if(CONFIG_BT)
  target_sources(app PRIVATE ${MF_ROOT}/ports/zephyr/mf_diag_gatt.c)
endif()
