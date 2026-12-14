/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * The native_sim stand in for the ESP32-S3 I2S receiver (dmic_esp32_i2s_sim.c): what a test hands it.
 */
#ifndef DMIC_ESP32_I2S_SIM_H_
#define DMIC_ESP32_I2S_SIM_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

/* The DMA buffers the microphone "records": played in a loop from the start after every dmic START. Not copied. */
void esp32_dmic_sim_source(const struct device *dev, const uint8_t *raw, size_t len);

/* The next `buffers` DMA interrupts never come (an overrun): their samples are not delivered. Cleared by START. */
void esp32_dmic_sim_skip(const struct device *dev, uint32_t buffers);

/* Whether the driver holds the light sleep power lock: taken at START, given back at STOP, and given back when START fails */
bool esp32_dmic_sim_pm_locked(const struct device *dev);

/* The next START fails inside the backend, as a clock or a DMA channel that could not be had would */
void esp32_dmic_sim_fail_next_start(const struct device *dev);

/* Raw buffers lost since the last START for want of a free block */
uint32_t esp32_dmic_sim_dropped(const struct device *dev);

#endif
