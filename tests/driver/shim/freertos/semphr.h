#pragma once
#include "freertos/FreeRTOS.h"

#define xSemaphoreTake(h, t) xQueueSemaphoreTake((h), (t))
#define xSemaphoreGive(h) xQueueGenericSend((h), NULL, 0, 0)
