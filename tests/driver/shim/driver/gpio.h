/* The GPIO side of ESP-IDF's I2S driver is the pin matrix, not the I2S registers; the reference run gives it no pins. */
#pragma once

#include <stdint.h>
#include "hal/gpio_types.h"
#include "esp_err.h"

#define GPIO_IS_VALID_GPIO(n) ((n) >= 0 && (n) <= 48)

esp_err_t gpio_set_direction(gpio_num_t gpio, gpio_mode_t mode);
