/* Just enough FreeRTOS (and heap_caps) for ESP-IDF's i2s_common.c, i2s_pdm.c and i2s_std.c to compile on a computer.
 * None of it runs for real: the init and enable paths only take a lock; the stubs are in idf_stubs.c. */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef void *QueueHandle_t;
typedef void *SemaphoreHandle_t;
typedef struct { int unused; } StaticQueue_t;
typedef struct { int unused; } StaticSemaphore_t;
typedef struct { int unused; } portMUX_TYPE;

#define portMAX_DELAY 0xffffffffu
#define portBASE_TYPE int
#define portMUX_INITIALIZER_UNLOCKED {0}
#define portENTER_CRITICAL(l) ((void)(l))
#define portEXIT_CRITICAL(l) ((void)(l))
#define portYIELD_FROM_ISR() ((void)0)
#define pdTRUE 1
#define pdFALSE 0
#define pdMS_TO_TICKS(ms) (ms)

QueueHandle_t xQueueGenericCreate(UBaseType_t n, UBaseType_t size, uint8_t type);
SemaphoreHandle_t xQueueCreateMutex(uint8_t type);
void vQueueDelete(QueueHandle_t q);
BaseType_t xQueueGenericReset(QueueHandle_t q, BaseType_t new_queue);
BaseType_t xQueueSemaphoreTake(QueueHandle_t q, uint32_t ticks);
BaseType_t xQueueGenericSend(QueueHandle_t q, const void *item, uint32_t ticks, BaseType_t pos);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, uint32_t ticks);
BaseType_t xQueueIsQueueFullFromISR(QueueHandle_t q);
BaseType_t xQueueReceiveFromISR(QueueHandle_t q, void *item, BaseType_t *woken);
BaseType_t xQueueSendFromISR(QueueHandle_t q, const void *item, BaseType_t *woken);

#define xQueueCreate(n, size) xQueueGenericCreate((n), (size), 0)
#define xSemaphoreCreateMutex() xQueueCreateMutex(1)
#define xSemaphoreCreateBinary() xQueueGenericCreate(1, 0, 3)
#define vSemaphoreDelete(h) vQueueDelete(h)
#define xQueueReset(q) xQueueGenericReset((q), 0)

/* heap_caps_calloc as calloc: the descriptors and buffers need not be DMA capable on a computer */
#define MALLOC_CAP_DEFAULT 0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_DMA 0
#define MALLOC_CAP_8BIT 0
static inline void *heap_caps_calloc(size_t n, size_t size, uint32_t caps) { (void)caps; return calloc(n, size); }
