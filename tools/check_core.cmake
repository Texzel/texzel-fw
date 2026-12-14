# Run with: cmake -DCORE_DIR=<path to core> -P check_core.cmake
# core/ is plain C that talks to the world only through hal/. Zephyr, Nordic, ESP and board names stay out.
file(GLOB CORE_FILES ${CORE_DIR}/*.c ${CORE_DIR}/*.h)
set(BAD_PATTERNS
    "#include[ \t]*<zephyr/"
    "#include[ \t]*<nrf"
    "#include[ \t]*<esp_"
    "#include[ \t]*<driver/"
    "CONFIG_[A-Z0-9_]+"
    "xiao_sense|omi_cv1|respeaker|xiao_esp32s3|nrf52840|nrf5340|esp32")
foreach(f ${CORE_FILES})
    file(READ ${f} text)
    foreach(p ${BAD_PATTERNS})
        if(text MATCHES "${p}")
            message(FATAL_ERROR "core/ must stay portable: ${f} matches '${p}'")
        endif()
    endforeach()
endforeach()
