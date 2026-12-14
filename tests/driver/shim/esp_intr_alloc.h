#pragma once

#include <stdint.h>

#define ESP_INTR_FLAG_INTRDISABLED (1 << 11)
#define ESP_INTR_FLAG_SHARED (1 << 8)
#define ESP_INTR_FLAG_LOWMED ((1 << 1) | (1 << 2) | (1 << 3))
#define ESP_INTR_FLAG_IRAM (1 << 10)
typedef void *intr_handle_t;
