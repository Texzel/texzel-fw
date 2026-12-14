add_test(NAME layout COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/tools/check_layout.cmake)
add_test(NAME esp_boards COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/tools/check_esp_boards.cmake)
add_test(NAME board_conf COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/tools/check_board_conf.cmake)
add_test(NAME gatt_perm_source COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/tools/check_gatt_perms.cmake)
add_test(NAME old_name_gate COMMAND ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1 python3 ${CMAKE_SOURCE_DIR}/tools/tests/test_old_name_gate.py)

# The brand source: files made from it are fresh, no user facing string writes the name, and a test brand shows everywhere (tools/tests/test_brand.py).
find_program(MF_PYTHON NAMES python3)
if(MF_PYTHON)
    add_test(NAME brand COMMAND ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1 ${MF_PYTHON} ${CMAKE_SOURCE_DIR}/tools/tests/test_brand.py)
else()
    message(WARNING "python3 not found: the brand test is not registered")
endif()

# the Python reference (the server's and the app's starting point) reproduces RFC 9180 A.3.3 and the committed vectors. It is skipped (exit 77) where the
# `cryptography` package is missing.
if(MF_PYTHON)
    add_test(NAME sec10_ref COMMAND ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1 ${MF_PYTHON} ${CMAKE_SOURCE_DIR}/tools/sec10_ref.py)
    set_tests_properties(sec10_ref PROPERTIES SKIP_RETURN_CODE 77)
endif()

add_library(unity STATIC unity/unity.c)
target_include_directories(unity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/unity)

# Fixtures shared with texzel-proto (src/texzel_proto/fixtures); `tools/sync_fixtures.py` copies them here.
set(MF_FIXTURES ${CMAKE_CURRENT_SOURCE_DIR}/fixtures)

# Every test_*.c is one executable with its own main, run by ctest.
file(GLOB MF_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.c)
file(GLOB MF_SUPPORT CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/support/*.c)

# the tests of sealing and signed commands run the real core over OpenSSL (tests/sec10/tb_crypto.c), with scripted keys, and check the same
# vectors as docs/sec10-protocol.md. Without OpenSSL's development files they are not built, and the configure step says so.
find_package(OpenSSL QUIET)
if(OPENSSL_FOUND)
    add_library(tb_crypto STATIC sec10/tb_crypto.c)
    target_link_libraries(tb_crypto PUBLIC mf_core OpenSSL::Crypto)
    target_include_directories(tb_crypto PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/sec10)
else()
    message(WARNING "OpenSSL development files not found: the sealed audio tests (hpke, seal, sec, store_seal) are not built")
endif()
set(MF_SEC10_DIR ${CMAKE_CURRENT_SOURCE_DIR}/sec10)
if(TARGET tb_crypto)
    add_executable(bench_seal bench_seal.c)
    target_link_libraries(bench_seal PRIVATE mf_core tb_crypto)
    target_compile_options(bench_seal PRIVATE -O2)
endif()

foreach(src ${MF_TESTS})
    get_filename_component(name ${src} NAME_WE)
    set(needs_tb FALSE)
    if(name MATCHES "^test_(hpke|seal|sec|store_seal)")
        set(needs_tb TRUE)
        if(NOT TARGET tb_crypto)
            continue()
        endif()
    endif()
    add_executable(${name} ${src} ${MF_SUPPORT})
    target_link_libraries(${name} PRIVATE mf_boards mf_core mfb_core unity)
    if(needs_tb)
        target_link_libraries(${name} PRIVATE tb_crypto)
        target_compile_definitions(${name} PRIVATE MF_SEC10_DIR="${MF_SEC10_DIR}")
    endif()
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support)
    target_compile_definitions(${name} PRIVATE MF_FIXTURE_DIR="${MF_FIXTURES}" _POSIX_C_SOURCE=200809L)   # strdup in the tests only
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wshadow -Werror)
    add_test(NAME ${name} COMMAND ${name})
endforeach()

# the host build of the hash routine that the ESP32-S3 firmware runs at start, and the Python test that compares its answer with hashlib over the same bytes
add_executable(flat_hash flat_hash.c)
target_link_libraries(flat_hash PRIVATE mf_core)
target_compile_options(flat_hash PRIVATE -Wall -Wextra -Wshadow -Werror)
if(MF_PYTHON)
    add_test(NAME image_tag COMMAND ${CMAKE_COMMAND} -E env PYTHONDONTWRITEBYTECODE=1 MF_FLAT_HASH=$<TARGET_FILE:flat_hash> ${MF_PYTHON} ${CMAKE_SOURCE_DIR}/tools/tests/test_image_tag.py)
endif()
