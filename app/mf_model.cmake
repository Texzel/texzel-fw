# The capability record of the wearable an image is for (boards/<dir>/capability*.c: values only) and the function that picks it.
# Shared by the application, the Twister tests and the benchmark image. Include it after project().
get_filename_component(MF_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)

target_sources(app PRIVATE ${MF_ROOT}/app/src/mf_model.c)
target_sources_ifdef(CONFIG_MF_MODEL_DK2 app PRIVATE ${MF_ROOT}/boards/xiao_sense/capability_dk2.c)
target_sources_ifdef(CONFIG_MF_MODEL_DK1 app PRIVATE ${MF_ROOT}/boards/xiao_sense/capability_dk1.c)
target_sources_ifdef(CONFIG_MF_MODEL_CV1 app PRIVATE ${MF_ROOT}/boards/omi_cv1/capability.c)
target_sources_ifdef(CONFIG_MF_MODEL_CLIP app PRIVATE ${MF_ROOT}/boards/respeaker_clip/capability.c)
target_sources_ifdef(CONFIG_MF_MODEL_XIAO_ESP32S3 app PRIVATE ${MF_ROOT}/boards/xiao_esp32s3/capability.c)
target_sources_ifdef(CONFIG_MF_MODEL_ESP32S3_I2S app PRIVATE ${MF_ROOT}/boards/esp32s3_i2s/capability.c)
target_sources_ifdef(CONFIG_MF_MODEL_ESP32S3_PDM app PRIVATE ${MF_ROOT}/boards/esp32s3_pdm/capability.c)
target_include_directories(app PRIVATE ${MF_ROOT}/app/src)
