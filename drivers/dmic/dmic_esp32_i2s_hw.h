/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP32-S3 I2S receiver, register level: what to write, in which order.
 *
 * This layer has no Zephyr in it. It is plain C over hal_espressif's i2s_hal and i2s_ll headers (the layer ESP-IDF's own driver calls),
 * so a computer can build it against a register file in ordinary memory and compare the writes with the ones ESP-IDF makes
 * (tests/driver). The Zephyr side (dmic_esp32_i2s.c) owns the clock gate, the pins, the DMA channel and the DMIC API.
 *
 * Reference: ESP-IDF v5.1.6, components/driver/i2s: i2s_pdm.c (i2s_channel_init_pdm_rx_mode), i2s_std.c (i2s_channel_init_std_mode),
 * i2s_common.c (i2s_new_channel, i2s_rx_channel_start, i2s_rx_channel_stop, i2s_del_channel). The order of the writes is theirs; a
 * difference would be a finding, and tests/driver fails on one.
 */
#ifndef DMIC_ESP32_I2S_HW_H_
#define DMIC_ESP32_I2S_HW_H_

#include "dmic_esp32_i2s_plan.h"
#include "hal/i2s_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The register side of taking the controller (ESP-IDF's i2s_platform_acquire_occupation, after the peripheral clock gate is opened) */
void esp32_i2s_hw_acquire(i2s_hal_context_t *hal);

/* The register side of giving it back (i2s_del_channel, then i2s_platform_release_occupation, before the peripheral clock gate closes) */
void esp32_i2s_hw_release(i2s_hal_context_t *hal);

/* Program the receiver for a plan, in ESP-IDF's order, and leave it stopped. */
void esp32_i2s_hw_configure(i2s_hal_context_t *hal, const struct esp32_i2s_hw_cfg *cfg, const struct esp32_i2s_hw_plan *plan);

/* The number of bytes after which the receiver ends a DMA buffer (rx_eof_num). Set before each DMA transfer. */
void esp32_i2s_hw_set_eof(i2s_hal_context_t *hal, uint32_t bytes);

/* Reset the receiver and its FIFO, ready for the DMA channel to start (ESP-IDF's i2s_rx_channel_start up to the DMA start) */
void esp32_i2s_hw_rx_prepare(i2s_hal_context_t *hal);

/* Let the receiver run (the last step of ESP-IDF's i2s_rx_channel_start) */
void esp32_i2s_hw_rx_run(i2s_hal_context_t *hal);

/* Stop the receiver (the first step of ESP-IDF's i2s_rx_channel_stop; the DMA channel is stopped after it) */
void esp32_i2s_hw_rx_halt(i2s_hal_context_t *hal);

#ifdef __cplusplus
}
#endif

#endif /* DMIC_ESP32_I2S_HW_H_ */
