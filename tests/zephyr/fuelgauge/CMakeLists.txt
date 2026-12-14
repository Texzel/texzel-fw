cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(mf_fuelgauge_test)

# The wrapper exactly as the Clip image builds it, over a stand in for the library's API (stub/): no Nordic code and no Seeed profile here.
get_filename_component(MF_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)
target_sources(app PRIVATE src/test_fg.c stub/stub.c ${MF_ROOT}/ports/zephyr/mf_fuel_gauge.c)
target_include_directories(app PRIVATE ${MF_ROOT}/ports/zephyr stub)
