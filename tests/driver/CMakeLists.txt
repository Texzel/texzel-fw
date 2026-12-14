# Host tests of the ESP32-S3 audio driver's register setup (drivers/dmic/dmic_esp32_i2s_hw.c).
#
#   cmake -S tests/driver -B ~/.cache/mf-build/driver -G Ninja [-DMF_IDF_SRC=<ESP-IDF v5.1.6 checkout>]
#   cmake --build ~/.cache/mf-build/driver && ctest --test-dir ~/.cache/mf-build/driver --output-on-failure
#
# The driver's hardware layer is plain C over hal_espressif's i2s_hal and i2s_ll headers, so it builds for the computer against a
# register file in ordinary memory. Every store to that file is recorded (register_log.c), and the stores are compared with the ones
# ESP-IDF's own driver makes for the same configuration. Those are recorded in tests/fixtures/esp32_i2s/ by `idf_record`, which runs
# ESP-IDF v5.1.6's driver and HAL unmodified (it needs the ESP-IDF source, read only). `register_sequences` needs only the recorded
# files and hal_espressif. With the ESP-IDF source at hand, `against_idf` records ESP-IDF again and compares that too.
# See README.md in this directory.
cmake_minimum_required(VERSION 3.20)
project(texzel_driver_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)

set(MF_HAL_ESPRESSIF "$ENV{HOME}/ncs/mf-esp/modules/hal/espressif" CACHE PATH "hal_espressif, as west fetches it for the ESP32 workspace")
set(MF_IDF_SRC "" CACHE PATH "ESP-IDF v5.1.6 source, read only; only idf_record needs it")

get_filename_component(MF_ROOT ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)
set(MF_FIXTURES ${MF_ROOT}/tests/fixtures/esp32_i2s)

# Every bit field store is one 32 bit store (as on the Xtensa), and the register file keeps its place in memory
set(MF_STORE_FLAGS -O1 -fstrict-volatile-bitfields -fno-toplevel-reorder)
set(MF_TEST_FLAGS ${MF_STORE_FLAGS} -Wall -Wextra -Werror)

# One variant is a HAL (hal_espressif's, or ESP-IDF's own) with the register file, the cases and the trace files built against it.
# The two cannot share a program (they define the same symbols), so ESP-IDF's run is a program of its own.
function(mf_variant name root)
    add_library(${name}_base STATIC ${root}/hal/i2s_hal.c register_log.c)
    target_include_directories(${name}_base PUBLIC
        ${CMAKE_CURRENT_LIST_DIR}/shim ${CMAKE_CURRENT_LIST_DIR} ${MF_ROOT}/drivers/dmic
        ${root}/hal/include ${root}/hal/esp32s3/include ${root}/hal/platform_port/include
        ${root}/soc/include ${root}/soc/esp32s3/include ${ARGN})
    target_compile_options(${name}_base PRIVATE ${MF_STORE_FLAGS} -w)
    add_library(${name}_cases STATIC cases.c trace_io.c)
    target_link_libraries(${name}_cases PUBLIC ${name}_base)
    target_compile_options(${name}_cases PRIVATE ${MF_TEST_FLAGS})
endfunction()

enable_testing()

# ---- ours, on hal_espressif's HAL (what the Zephyr build compiles against)
set(HAL ${MF_HAL_ESPRESSIF}/components)
mf_variant(ours ${HAL} ${HAL}/esp_common/include)

add_library(mf_i2s_hw STATIC ${MF_ROOT}/drivers/dmic/dmic_esp32_i2s_hw.c ${MF_ROOT}/drivers/dmic/dmic_esp32_i2s_plan.c ours.c)
target_link_libraries(mf_i2s_hw PUBLIC ours_cases)
target_compile_options(mf_i2s_hw PRIVATE ${MF_TEST_FLAGS})

add_executable(test_register_sequences test_register_sequences.c)
target_link_libraries(test_register_sequences PRIVATE mf_i2s_hw)
target_compile_definitions(test_register_sequences PRIVATE MF_FIXTURE_DIR="${MF_FIXTURES}")
target_compile_options(test_register_sequences PRIVATE ${MF_TEST_FLAGS})
add_test(NAME register_sequences COMMAND test_register_sequences)
set_tests_properties(register_sequences PROPERTIES SKIP_RETURN_CODE 77)

add_executable(test_plan test_plan.c)
target_link_libraries(test_plan PRIVATE mf_i2s_hw)
target_compile_options(test_plan PRIVATE ${MF_TEST_FLAGS})
add_test(NAME plan COMMAND test_plan)

# ---- ESP-IDF's, on its own HAL
if(MF_IDF_SRC)
    set(IDF ${MF_IDF_SRC}/components)
    mf_variant(idf ${IDF} ${IDF}/esp_common/include)

    add_library(idf_i2s STATIC
        ${IDF}/driver/i2s/i2s_common.c ${IDF}/driver/i2s/i2s_pdm.c ${IDF}/driver/i2s/i2s_std.c
        ${IDF}/soc/esp32s3/i2s_periph.c idf_stubs.c idf_ref.c)
    target_include_directories(idf_i2s PUBLIC
        ${IDF}/driver/i2s ${IDF}/driver/i2s/include ${IDF}/driver/include ${IDF}/esp_hw_support/include
        ${IDF}/esp_rom/include ${IDF}/esp_system/include)
    target_link_libraries(idf_i2s PUBLIC idf_cases)
    target_compile_options(idf_i2s PRIVATE ${MF_STORE_FLAGS} -w)

    add_executable(idf_record idf_record.c)
    target_link_libraries(idf_record PRIVATE idf_i2s)
    target_compile_definitions(idf_record PRIVATE MF_FIXTURE_DIR="${MF_FIXTURES}")
    target_compile_options(idf_record PRIVATE ${MF_TEST_FLAGS})

    # ESP-IDF recorded again into the build directory, and ours compared with that
    add_test(NAME idf_record_live COMMAND idf_record ${CMAKE_BINARY_DIR}/live)
    set_tests_properties(idf_record_live PROPERTIES FIXTURES_SETUP live_idf SKIP_RETURN_CODE 77)
    add_test(NAME against_idf COMMAND test_register_sequences ${CMAKE_BINARY_DIR}/live)
    set_tests_properties(against_idf PROPERTIES FIXTURES_REQUIRED live_idf SKIP_RETURN_CODE 77)
endif()
