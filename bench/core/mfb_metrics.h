/* The metrics of the benchmark: names and units in one table, in the order of tests/fixtures/fielddiag/metrics.tsv (a host test compares them). */
#ifndef MFB_METRICS_H
#define MFB_METRICS_H

#include <stdbool.h>

typedef enum {
    M_BOOT_MS, M_BOOT_MIC_MS, M_NOISE_DBFS, M_NOISE_P95_DBFS, M_DC_LSB, M_TONE_DBFS, M_TONE_PEAK, M_SNR_DB, M_CLIPPED_FRAMES,
    M_LOST_SAMPLES, M_GAP_EVENTS, M_LONGEST_GAP_SAMPLES, M_OPUS_ENCODE_US, M_OPUS_CPU_PCT, M_OPUS_BYTES_PER_S, M_CARD_SIZE_MB, M_CARD_INIT_MS, M_CARD_WRITE_US, M_CARD_SYNC_MS,
    M_CARD_WRITE_KBPS, M_CARD_WORST_STALL_MS, M_BLE_CONNECT_MS, M_BLE_MTU, M_BLE_INTERVAL_MS, M_BLE_THROUGHPUT_KBPS, M_BLE_RETRIES,
    M_WAKE_LATENCY_US, M_CLOCK_DRIFT_PPM, M_CLOCK_SPAN_S, M_RAM_STATIC_KB, M_RAM_TOTAL_KB, M_STACK_USED_B, M_STACK_SIZE_B,
    M_COUNT
} mfb_m_t;

typedef struct {
    const char *name;
    bool stat;                 /* a distribution (min, median, p95, max), not one value */
    const char *unit;
} mfb_metric_t;

extern const mfb_metric_t mfb_metrics[M_COUNT];

#endif
