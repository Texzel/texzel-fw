cmake_minimum_required(VERSION 3.20.0)

# A board's own Kconfig fragment and devicetree overlay live under boards/<dir>/ and are handed to west by tools/mfb (the board name is
# not known to CMake before Zephyr is found, so the application cannot pick them itself):
#   tools/mfb dk2 | dk1 | cv1 | clip | esp32s3 | sim
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(texzel_fw)

include(${CMAKE_CURRENT_LIST_DIR}/mf_sources.cmake)
