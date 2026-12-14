# Run with: cmake -DROOT=<repo root> -P check_layout.cmake
# The layout of the repository: every board has its directory and its notes.
foreach(dir app bench bench/core core hal ports/zephyr ports/esp-idf tests tools docs
        boards/xiao_sense boards/omi_cv1 boards/respeaker_clip boards/xiao_esp32s3 boards/esp32s3_i2s boards/esp32s3_pdm
        drivers/dmic dts/bindings/audio)
    if(NOT IS_DIRECTORY ${ROOT}/${dir})
        message(FATAL_ERROR "missing ${dir}/")
    endif()
endforeach()
foreach(board xiao_sense omi_cv1 respeaker_clip xiao_esp32s3 esp32s3_i2s esp32s3_pdm)
    if(NOT EXISTS ${ROOT}/boards/${board}/README.md)
        message(FATAL_ERROR "boards/${board}/README.md is missing")
    endif()
endforeach()
if(NOT EXISTS ${ROOT}/west.yml)
    message(FATAL_ERROR "west.yml is missing")
endif()
