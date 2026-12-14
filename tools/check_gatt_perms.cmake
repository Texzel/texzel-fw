# Run with: cmake -DROOT=<repo root> -P check_gatt_perms.cmake
# Every Bluetooth attribute of the Zephyr port takes its permission from ports/zephyr/mf_perm_zephyr.h, which core/mf_gatt_perm.h and
# tests/test_gatt_perm.c hold to the rule "authenticated key for every read and write". So: no source file of the port or the application names a
# BT_GATT_PERM_ macro itself, the header uses only the authenticated ones (and NONE for a value that only notifies), and the two services are the
# only GATT services in the image.
set(PORT ${ROOT}/ports/zephyr)
file(GLOB SOURCES ${PORT}/*.c ${ROOT}/app/src/*.c)
set(ALLOWED BT_GATT_PERM_WRITE_AUTHEN BT_GATT_PERM_WRITE_LESC BT_GATT_PERM_READ_AUTHEN BT_GATT_PERM_READ_LESC BT_GATT_PERM_NONE)

foreach(f ${SOURCES})
    file(READ ${f} text)
    if(text MATCHES "BT_GATT_PERM_")
        message(FATAL_ERROR "${f} names a BT_GATT_PERM_ macro. Use the MF_PERM_ macros of ports/zephyr/mf_perm_zephyr.h.")
    endif()
endforeach()

file(READ ${PORT}/mf_perm_zephyr.h header)
string(REGEX MATCHALL "BT_GATT_PERM_[A-Z_]+" used "${header}")
foreach(tok ${used})
    list(FIND ALLOWED ${tok} at)
    if(at EQUAL -1)
        message(FATAL_ERROR "ports/zephyr/mf_perm_zephyr.h uses ${tok}, which is not an authenticated permission.")
    endif()
endforeach()

set(services 0)
foreach(f ${SOURCES})
    file(READ ${f} text)
    string(REGEX MATCHALL "BT_GATT_SERVICE_DEFINE\\(" found "${text}")
    list(LENGTH found n)
    math(EXPR services "${services} + ${n}")
endforeach()
if(NOT services EQUAL 2)
    message(FATAL_ERROR "Expected 2 GATT services (relay, diagnostics), found ${services}. Add the new one to core/mf_gatt_perm.c and to this check.")
endif()

# every characteristic and CCC of the two services uses an MF_PERM_ macro
foreach(name mf_ble_gatt.c mf_diag_gatt.c)
    file(READ ${PORT}/${name} text)
    string(REGEX MATCHALL "BT_GATT_(CHARACTERISTIC|CCC)\\(" decls "${text}")
    string(REGEX MATCHALL "MF_PERM_(WRITE|NOTIFY_VALUE|CCC)" perms "${text}")
    list(LENGTH decls d)
    list(LENGTH perms p)
    if(NOT d EQUAL p)
        message(FATAL_ERROR "${name}: ${d} characteristics and CCCs, ${p} MF_PERM_ uses. Each one needs exactly one.")
    endif()
endforeach()
message(STATUS "gatt permissions: ok")
