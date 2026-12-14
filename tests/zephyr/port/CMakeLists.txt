cmake_minimum_required(VERSION 3.20.0)
set(MF_NO_MAIN ON)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(mf_port_test)

include(${CMAKE_CURRENT_LIST_DIR}/../../../app/mf_sources.cmake)
target_sources(app PRIVATE src/test_port.c)
