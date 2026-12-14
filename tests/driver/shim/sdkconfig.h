/* Host build of the ESP-IDF I2S code: the configuration the ESP32-S3 build of hal_espressif would have, as far as the I2S code reads it. */
#pragma once

#define CONFIG_IDF_TARGET_ESP32S3 1
#define CONFIG_IDF_TARGET "esp32s3"
#define CONFIG_HAL_ASSERTION_EQUALS_SYSTEM 1
