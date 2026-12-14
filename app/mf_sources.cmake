# The application's sources and the port, shared by the image (app/CMakeLists.txt) and the Twister tests (tests/zephyr/*/CMakeLists.txt).
# Include it after project(). Set MF_NO_MAIN before it when the caller brings its own main (ztest does).
get_filename_component(MF_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)

add_subdirectory(${MF_ROOT}/ports/zephyr ${CMAKE_CURRENT_BINARY_DIR}/mf)

target_sources(app PRIVATE ${MF_ROOT}/app/src/mf_app.c ${MF_ROOT}/app/src/mf_app_diag.c)
if(NOT MF_NO_MAIN)
  target_sources(app PRIVATE ${MF_ROOT}/app/src/main.c)
endif()
include(${CMAKE_CURRENT_LIST_DIR}/mf_model.cmake)
