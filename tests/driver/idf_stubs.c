/*
 * What ESP-IDF's I2S driver calls that does not reach the I2S registers: FreeRTOS queues and semaphores, the GDMA channel, the pin matrix,
 * the log. None of it is behaviour under test; the I2S registers are, and they are written by the driver's own code (i2s_common.c,
 * i2s_pdm.c, i2s_std.c) and the HAL, run unmodified.
 */
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "esp_private/gdma.h"
#include "esp_private/i2s_platform.h"
#include "esp_private/periph_ctrl.h"

/* ---- FreeRTOS: a queue or a semaphore is a heap block, and nothing waits */
QueueHandle_t xQueueGenericCreate(UBaseType_t n, UBaseType_t size, uint8_t type) { (void)n; (void)size; (void)type; return calloc(1, 16); }
SemaphoreHandle_t xQueueCreateMutex(uint8_t type) { (void)type; return calloc(1, 16); }
void vQueueDelete(QueueHandle_t q) { free(q); }
BaseType_t xQueueGenericReset(QueueHandle_t q, BaseType_t new_queue) { (void)q; (void)new_queue; return 1; }
BaseType_t xQueueSemaphoreTake(QueueHandle_t q, uint32_t ticks) { (void)q; (void)ticks; return 1; }
BaseType_t xQueueGenericSend(QueueHandle_t q, const void *item, uint32_t ticks, BaseType_t pos) { (void)q; (void)item; (void)ticks; (void)pos; return 1; }
BaseType_t xQueueReceive(QueueHandle_t q, void *item, uint32_t ticks) { (void)q; (void)item; (void)ticks; return 0; }
BaseType_t xQueueIsQueueFullFromISR(QueueHandle_t q) { (void)q; return 0; }
BaseType_t xQueueReceiveFromISR(QueueHandle_t q, void *item, BaseType_t *woken) { (void)q; (void)item; (void)woken; return 0; }
BaseType_t xQueueSendFromISR(QueueHandle_t q, const void *item, BaseType_t *woken) { (void)q; (void)item; (void)woken; return 1; }

/* ---- clocks: the peripheral clock gate is the SYSTEM block, not the I2S registers, and is not recorded */
void periph_module_enable(periph_module_t m) { (void)m; }
void periph_module_disable(periph_module_t m) { (void)m; }
uint32_t esp_clk_xtal_freq(void) { return 40000000u; }

/* ---- the pin matrix */
void esp_rom_gpio_connect_in_signal(uint32_t gpio, uint32_t sig, bool inv) { (void)gpio; (void)sig; (void)inv; }
void esp_rom_gpio_connect_out_signal(uint32_t gpio, uint32_t sig, bool out_inv, bool oen_inv)
{
	(void)gpio; (void)sig; (void)out_inv; (void)oen_inv;
}
esp_err_t gpio_set_direction(gpio_num_t gpio, gpio_mode_t mode) { (void)gpio; (void)mode; return ESP_OK; }
const uint32_t GPIO_PIN_MUX_REG[49];

/* ---- GDMA: the channel only exists; the receiver's registers are all this run records */
esp_err_t gdma_new_channel(const gdma_channel_alloc_config_t *cfg, gdma_channel_handle_t *ret)
{
	(void)cfg;
	*ret = calloc(1, 16);
	return ESP_OK;
}
esp_err_t gdma_del_channel(gdma_channel_handle_t chan) { free(chan); return ESP_OK; }
esp_err_t gdma_connect(gdma_channel_handle_t chan, gdma_trigger_t trig) { (void)chan; (void)trig; return ESP_OK; }
esp_err_t gdma_disconnect(gdma_channel_handle_t chan) { (void)chan; return ESP_OK; }
esp_err_t gdma_register_rx_event_callbacks(gdma_channel_handle_t chan, gdma_rx_event_callbacks_t *cbs, void *user)
{
	(void)chan; (void)cbs; (void)user;
	return ESP_OK;
}
esp_err_t gdma_register_tx_event_callbacks(gdma_channel_handle_t chan, gdma_tx_event_callbacks_t *cbs, void *user)
{
	(void)chan; (void)cbs; (void)user;
	return ESP_OK;
}
esp_err_t gdma_start(gdma_channel_handle_t chan, intptr_t desc) { (void)chan; (void)desc; return ESP_OK; }
esp_err_t gdma_stop(gdma_channel_handle_t chan) { (void)chan; return ESP_OK; }
esp_err_t gdma_reset(gdma_channel_handle_t chan) { (void)chan; return ESP_OK; }
