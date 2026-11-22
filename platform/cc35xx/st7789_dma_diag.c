#include "st7789_dma_diag.h"
#include <stdio.h>

int st7789_tx_step(st7789_dma_status_t *status, uint32_t mis, unsigned remaining, int pending)
{
    int done = pending && (mis & ST7789_TX_DMA_DONE) && !remaining;
    uint32_t unexpected = done ? mis & ~ST7789_TX_DMA_DONE : mis;
    if (unexpected || !done) {
        ++status->unexpected;
        status->unexpected_bits |= unexpected;
    }
    if (done) { ++status->tx_completed; }
    return done;
}

void st7789_idle_account(st7789_dma_status_t *status, uint32_t begin_us, uint32_t end_us)
{
    uint32_t elapsed = end_us - begin_us;
    if (elapsed > status->idle_wait_max_us) { status->idle_wait_max_us = elapsed; }
}

size_t st7789_dma_status_format(char *out, size_t capacity, const st7789_dma_status_t *s)
{
#if CC35_LCD_DMA_SDK
    int n = snprintf(out, capacity, "LCD DMA STATUS path=sdk completed=%lu failed=%lu canceled=%lu "
        "csn_deassert=%lu other=%lu short=%lu\r\n",
        (unsigned long)s->completed, (unsigned long)s->failed, (unsigned long)s->canceled,
        (unsigned long)s->csn_deassert, (unsigned long)s->other, (unsigned long)s->short_count);
#else
    int n = snprintf(out, capacity, "LCD DMA STATUS path=txonly jobs=%lu completed=%lu unexpected=%lu "
        "unexpected_bits=%08lx idle_wait_max_us=%lu cancels=%lu sdk_completed=%lu failed=%lu canceled=%lu "
        "csn_deassert=%lu other=%lu short=%lu\r\n",
        (unsigned long)s->jobs, (unsigned long)s->tx_completed, (unsigned long)s->unexpected,
        (unsigned long)s->unexpected_bits, (unsigned long)s->idle_wait_max_us, (unsigned long)s->cancels,
        (unsigned long)s->completed, (unsigned long)s->failed, (unsigned long)s->canceled,
        (unsigned long)s->csn_deassert, (unsigned long)s->other, (unsigned long)s->short_count);
#endif
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

uint32_t st7789_dma_priority_value(uint32_t boot, unsigned tx, unsigned rx, int lcd)
{
    if (!lcd || tx >= 14u || rx >= 14u || tx == rx) { return boot; }
    /* PRIOEN[0], CH1ST[11:8], CH2ND[19:16], MAXBLOCKS[28:24]. */
    return (boot & ~UINT32_C(0x1f0f0f01)) | 1u | (tx << 8) | (rx << 16) | (8u << 24);
}

unsigned st7789_dma_priority_second(unsigned lcd_rx, unsigned flash_rx, int xflash, int sdk)
{
    return xflash && !sdk ? flash_rx : lcd_rx;
}

st7789_dma_class_t st7789_dma_classify(const st7789_dma_event_t *e,
    uint32_t cancel_begin, uint32_t cancel_end)
{
    uint32_t pc = e->pc & ~1u;
    int ours = pc >= cancel_begin && pc < cancel_end;
    if ((e->address & 0xfffu) != 0x10u) {
        /* Normal SPI setup rewrites JCTL before enabling DMA requests. The
         * handler masks CHCTL to just this handle's LCD nibbles. */
        return e->active && (e->dmacr & 0x101u) && e->value != e->previous ?
            ST7789_DMA_CONFIG : ST7789_DMA_IGNORE;
    }
    /* TCTL2 is write-only. RUN+processing is the cheap start path. INIT
     * leaves RUN=0/HWEVENT=0; ABORT leaves HWEVENT=2. Never discard an
     * ambiguous stopped channel, even with SPI requests still enabled. */
    if ((e->address & 0xfffu) == 0x10u && !ours &&
        (e->sta & 0x10007u) == 0x10000u && (e->dmacr & 0x101u)) {
        return ST7789_DMA_START;
    }
    return ours ? ST7789_DMA_OURS : ST7789_DMA_FOREIGN;
}

void st7789_dma_record(st7789_dma_ring_t *r, st7789_dma_event_t *e,
    st7789_dma_class_t classification)
{
    if (classification == ST7789_DMA_START) { ++r->starts; return; }
    if (classification == ST7789_DMA_IGNORE) { return; }
    e->ours = classification == ST7789_DMA_OURS;
    if (classification == ST7789_DMA_CONFIG) { ++r->configs; }
    else {
        ++r->total;
        if (!e->ours) { ++r->foreign; r->last_foreign_us = e->time_us; r->have_foreign = 1; }
    }
    r->events[r->next] = *e;
    r->next = (r->next + 1u) % ST7789_TRACE_EVENTS;
    if (r->count < ST7789_TRACE_EVENTS) { ++r->count; }
}

size_t st7789_dma_event_format(char *out, size_t capacity, const st7789_dma_event_t *e)
{
    const char *kind = (e->address & 0xfffu) != 0x10u ? "CONFIG" :
        (e->sta & 7u) == 2u ? "ABORT" : (e->sta & 0x10007u) == 0 ? "INIT?" : "UNKNOWN";
    int n = snprintf(out, capacity, "LCD DMA EVENT us=%lu addr=%08lx ch=%lu kind=%s "
        "sta=%08lx tsta=%08lx dmacr=%08lx pc=%08lx lr=%08lx xpsr=%08lx ipsr=%lu "
        "exc_return=%08lx stack=%s active=%lu ours=%lu value=%08lx previous=%08lx task=%.*s\r\n",
        (unsigned long)e->time_us, (unsigned long)e->address, (unsigned long)e->channel, kind,
        (unsigned long)e->sta, (unsigned long)e->tsta, (unsigned long)e->dmacr,
        (unsigned long)e->pc, (unsigned long)e->lr, (unsigned long)e->xpsr,
        (unsigned long)(e->xpsr & 0x1ffu), (unsigned long)e->exc_return,
        e->exc_return & 4u ? "PSP" : "MSP", (unsigned long)e->active,
        (unsigned long)e->ours, (unsigned long)e->value, (unsigned long)e->previous,
        (int)ST7789_TRACE_TASK, e->task);
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

size_t st7789_dma_trace_format(char *out, size_t capacity, unsigned row, const st7789_dma_trace_t *t)
{
    if (!row) {
        int n = snprintf(out, capacity, "LCD DMA TRACE enabled=%lu comparators=%lu/%lu C_DEBUGEN=%lu "
            "MON_EN=%lu SDME=%lu DAUTHCTRL=%08lx reason=%lu self_test=%lu "
            "starts=%lu aborts=%lu foreign=%lu configs=%lu handler_max_us=%lu "
            "DAUTHSTATUS=%08lx test_DHCSR=%08lx test_DEMCR=%08lx test_mask=%08lx\r\n",
            (unsigned long)t->enabled, (unsigned long)t->used, (unsigned long)t->available,
            (unsigned long)t->debugen, (unsigned long)t->mon_en, (unsigned long)t->sdme,
            (unsigned long)t->dauthctrl, (unsigned long)t->reason, (unsigned long)t->self_test,
            (unsigned long)t->ring.starts, (unsigned long)t->ring.total,
            (unsigned long)t->ring.foreign, (unsigned long)t->ring.configs, (unsigned long)t->handler_max_us,
            (unsigned long)t->dauthstatus, (unsigned long)t->test_dhcsr, (unsigned long)t->test_demcr,
            (unsigned long)t->test_mask);
        return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
    }
    if (row > t->ring.count) { return 0; }
    unsigned i = (t->ring.next + ST7789_TRACE_EVENTS - t->ring.count + row - 1u) % ST7789_TRACE_EVENTS;
    return st7789_dma_event_format(out, capacity, &t->ring.events[i]);
}
