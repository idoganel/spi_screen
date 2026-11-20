#ifndef ST7789_DIAG_H
#define ST7789_DIAG_H
#include <stddef.h>
#include <stdint.h>
#include "wifi_hif_stats.h"
#include "st7789_dma_diag.h"

#define ST7789_DIAG_REGS 28u
typedef struct {
    uint32_t timeouts, recovered, latched, consecutive;
} st7789_recovery_t;
typedef struct {
    uint32_t spi_base, tx_channel, rx_channel, bits, order, staged;
    uint32_t bytes, hz, elapsed_us, timeout_ms;
    uint16_t x, y, width, height;
    uint32_t regs[ST7789_DIAG_REGS];
    wifi_hif_stats_t hif;
#if CC35_DMA_TRACE
    st7789_dma_trace_t trace;
    uint32_t foreign_age_us;
#endif
} st7789_snapshot_t;
typedef uint32_t (*st7789_reg_read_t)(uint32_t address, void *context);
uint32_t st7789_timeout_ms(uint32_t bytes, uint32_t hz);
int st7789_recovery_timeout(st7789_recovery_t *state, int quiesced);
void st7789_recovery_success(st7789_recovery_t *state);
void st7789_snapshot_capture(st7789_snapshot_t *snapshot, st7789_reg_read_t read, void *context);
void st7789_snapshot_keep_first(st7789_snapshot_t *first, const st7789_snapshot_t *last, uint32_t prior_timeouts);
/* Row 0 is counters/job, rows 1..REGS raw registers, final two rows HIF.
 * Returns zero at end or if the caller's buffer cannot hold the full row. */
size_t st7789_snapshot_format(char *out, size_t capacity, unsigned row,
    const st7789_recovery_t *state, const st7789_snapshot_t *snapshot);
#endif
