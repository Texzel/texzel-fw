/*
 * ESP-IDF's own I2S driver (v5.1.6, unmodified) run on the computer against the recorded register file.
 *
 * The driver is given the same configuration as ours (a struct esp32_i2s_hw_cfg), made with its public API: i2s_new_channel,
 * i2s_channel_init_pdm_rx_mode or i2s_channel_init_std_mode, i2s_channel_enable, i2s_channel_disable, i2s_del_channel. What reaches
 * the registers is what a board would see from ESP-IDF; the FreeRTOS, GDMA, GPIO and clock calls that do not reach them are stubs
 * (idf_stubs.c).
 */
#ifndef IDF_REF_H_
#define IDF_REF_H_

#include "cases.h"

/* Run ESP-IDF for a configuration. The register log holds the stores; start from reglog_clear(). */
void idf_ref_run(const struct esp32_i2s_hw_cfg *cfg, struct run_result *out);

#endif
