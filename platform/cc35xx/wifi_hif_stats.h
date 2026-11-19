#ifndef CC35_WIFI_HIF_STATS_H
#define CC35_WIFI_HIF_STATS_H
#include <stdint.h>
typedef struct {
    uint32_t reads, writes, errors, read_bytes, write_bytes, max_us;
    uint32_t ns_overlap, secure_calls, hif_reads, hif_writes, hif_errors;
    uint32_t hif_active, hif_start_us, hif_max_us, hif_last_error;
} wifi_hif_stats_t;
#endif
