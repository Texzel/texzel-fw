# Host build of core/ and its Unity tests. This is the whole build on a computer: no Zephyr, no SDK.
# The boards build with west (see west.yml and docs/building.md); nothing here needs them.
cmake_minimum_required(VERSION 3.20)
project(texzel_fw C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MF_SANITIZE "Build the host tests with AddressSanitizer and UBSan" ON)

add_library(mf_core STATIC)
file(GLOB MF_CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/core/*.c)
target_sources(mf_core PRIVATE ${MF_CORE_SOURCES})
target_include_directories(mf_core PUBLIC ${CMAKE_SOURCE_DIR}/core ${CMAKE_SOURCE_DIR}/hal)
target_compile_options(mf_core PRIVATE -Wall -Wextra -Wshadow -Wpedantic -Werror)
target_link_libraries(mf_core PUBLIC m)       # the speech detector uses single precision math

# The benchmark's plain C (audio measurements and the metric table, bench/core): host tested like core/.
add_library(mfb_core STATIC)
file(GLOB MFB_CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/bench/core/*.c)
target_sources(mfb_core PRIVATE ${MFB_CORE_SOURCES})
target_include_directories(mfb_core PUBLIC ${CMAKE_SOURCE_DIR}/bench/core)
target_compile_options(mfb_core PRIVATE -Wall -Wextra -Wshadow -Wpedantic -Werror)
target_link_libraries(mfb_core PUBLIC mf_core m)

# What each board is, as values (boards/<name>/capability*.c). Only the values; the host tests check them against the shared fixtures.
file(GLOB MF_BOARD_CAPS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/boards/*/capability*.c)
add_library(mf_boards STATIC ${MF_BOARD_CAPS})
target_link_libraries(mf_boards PUBLIC mf_core)
target_compile_options(mf_boards PRIVATE -Wall -Wextra -Wshadow -Wpedantic -Werror)

# core/ must never see a platform header or a board name. This fails the build if it does.
add_custom_target(mf_core_clean_room ALL
    COMMAND ${CMAKE_COMMAND} -DCORE_DIR=${CMAKE_SOURCE_DIR}/core -P ${CMAKE_SOURCE_DIR}/tools/check_core.cmake
    COMMENT "Checking that core/ has no platform headers or board names")

if(MF_SANITIZE)
    target_compile_options(mf_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(mf_core PUBLIC -fsanitize=address,undefined)
endif()

enable_testing()
add_subdirectory(tests)
