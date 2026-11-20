#include "st7789_diag.h"
#include <stdio.h>

uint32_t st7789_timeout_ms(uint32_t bytes, uint32_t hz)
{
    /* Driver jobs are <=16383 B, so this multiplication fits in 32 bits. */
    if (!hz || bytes > 16383u) { return 5243u; }
    if (hz >= bytes * 1600u) { return 20u; }
    uint32_t ms = (bytes * 32000u + hz - 1u) / hz;
    return ms < 20u ? 20u : ms;
}

int st7789_recovery_timeout(st7789_recovery_t *state, int quiesced)
{
    ++state->timeouts;
    if (!quiesced || state->consecutive || state->latched) {
        state->latched = 1;
        return -1;
    }
    state->consecutive = 1;
    ++state->recovered;
    return 0;
}

void st7789_recovery_success(st7789_recovery_t *state)
{
    state->consecutive = 0;
}

static uint32_t st7789_reg_address(const st7789_snapshot_t *s, unsigned i, const char **name)
{
    static const uint16_t spi_offsets[] = {0x44, 0x48, 0x4c, 0x114, 0x160, 0x100, 0x104};
    static const char *const spi_names[] = {"IMASK", "RIS", "MIS", "DMACR", "STA", "CTL0", "CTL1"};
    static const uint16_t global_offsets[] = {0, 4, 0x18};
    static const char *const global_names[] = {"CHCTL0", "CHCTL1", "PRIOCFG"};
    static const uint16_t irq_offsets[] = {0, 0x14, 0x18, 0x1000, 0x1014, 0x1018};
    static const char *const irq_names[] = {"SIMASK", "SRIS", "SMIS", "NSIMASK", "NSRIS", "NSMIS"};
    static const uint8_t channel_offsets[] = {0, 4, 8, 0xc, 0x14, 0x1c};
    static const char *const channel_names[] = {"STA", "TIPTR", "OPTR", "TCTL", "TSTA", "JCTL"};
    if (i < 7) { *name = spi_names[i]; return s->spi_base + spi_offsets[i]; }
    i -= 7;
    if (i < 3) { *name = global_names[i]; return 0x41a00000u + global_offsets[i]; }
    i -= 3;
    if (i < 6) { *name = irq_names[i]; return 0x41104000u + irq_offsets[i]; }
    i -= 6;
    *name = channel_names[i % 6];
    return 0x41a01000u + (i < 6 ? s->tx_channel : s->rx_channel) * 0x1000u + channel_offsets[i % 6];
}

void st7789_snapshot_capture(st7789_snapshot_t *s, st7789_reg_read_t read, void *context)
{
    for (unsigned i = 0; i < ST7789_DIAG_REGS; ++i) {
        const char *name;
        s->regs[i] = read(st7789_reg_address(s, i, &name), context);
    }
}

void st7789_snapshot_keep_first(st7789_snapshot_t *first, const st7789_snapshot_t *last, uint32_t prior_timeouts)
{
    if (!prior_timeouts) { *first = *last; }
}

size_t st7789_snapshot_format(char *out, size_t capacity, unsigned row,
    const st7789_recovery_t *r, const st7789_snapshot_t *s)
{
    int n;
    if (!row) {
        n = snprintf(out, capacity, "LCD TIMEOUTS count=%lu recovered=%lu latched=%lu consecutive=%lu "
            "bits=%lu order=%lu staged=%lu bytes=%lu hz=%lu window=%u,%u,%u,%u elapsed_us=%lu timeout_ms=%lu\r\n",
            (unsigned long)r->timeouts, (unsigned long)r->recovered, (unsigned long)r->latched,
            (unsigned long)r->consecutive, (unsigned long)s->bits, (unsigned long)s->order,
            (unsigned long)s->staged, (unsigned long)s->bytes, (unsigned long)s->hz,
            s->x, s->y, s->width, s->height, (unsigned long)s->elapsed_us, (unsigned long)s->timeout_ms);
    } else if (row <= ST7789_DIAG_REGS) {
        const char *name;
        unsigned i = row - 1;
        uint32_t address = st7789_reg_address(s, i, &name);
        n = snprintf(out, capacity, "LCD TIMEOUT %s%lu %s addr=%08lx value=%08lx%s\r\n",
            i < 7 ? "SPI" : i < 16 ? "GLOBAL" : "CH",
            (unsigned long)(i < 7 ? s->spi_base == 0x41230000u : i < 16 ? 0 : i < 22 ? s->tx_channel : s->rx_channel), name,
            (unsigned long)address, (unsigned long)s->regs[i],
            !CC35_LCD_DMA_SDK && i >= 22 ? " role=rx-unused" : "");
    } else if (row == ST7789_DIAG_REGS + 1) {
        n = snprintf(out, capacity, "LCD TIMEOUT HIF reads=%lu writes=%lu errors=%lu read_bytes=%lu write_bytes=%lu "
            "max_us=%lu ns_overlap=%lu secure_calls=%lu\r\n", (unsigned long)s->hif.reads,
            (unsigned long)s->hif.writes, (unsigned long)s->hif.errors, (unsigned long)s->hif.read_bytes,
            (unsigned long)s->hif.write_bytes, (unsigned long)s->hif.max_us,
            (unsigned long)s->hif.ns_overlap, (unsigned long)s->hif.secure_calls);
    } else if (row == ST7789_DIAG_REGS + 2) {
        n = snprintf(out, capacity, "LCD TIMEOUT HIF reads=%lu writes=%lu errors=%lu active=%lu start_us=%lu "
            "max_us=%lu last_error=%lu\r\n", (unsigned long)s->hif.hif_reads, (unsigned long)s->hif.hif_writes,
            (unsigned long)s->hif.hif_errors, (unsigned long)s->hif.hif_active,
            (unsigned long)s->hif.hif_start_us, (unsigned long)s->hif.hif_max_us,
            (unsigned long)s->hif.hif_last_error);
    }
#if CC35_DMA_TRACE
    else if (row == ST7789_DIAG_REGS + 3) {
        n = snprintf(out, capacity, "LCD TIMEOUT foreign_valid=%lu foreign_age_us=%lu\r\n",
            (unsigned long)s->trace.ring.have_foreign, (unsigned long)s->foreign_age_us);
    } else {
        return st7789_dma_trace_format(out, capacity, row - ST7789_DIAG_REGS - 4, &s->trace);
    }
#else
    else { return 0; }
#endif
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}
