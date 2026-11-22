#ifndef ST7789_DMA_DIAG_H
#define ST7789_DMA_DIAG_H
#include <stddef.h>
#include <stdint.h>

#ifndef CC35_DMA_TRACE
#define CC35_DMA_TRACE 0
#endif
#ifndef CC35_LCD_DMA_SDK
#define CC35_LCD_DMA_SDK 0
#endif
#define ST7789_TRACE_EVENTS 8u
#define ST7789_TRACE_WATCHES 6u
#define ST7789_TRACE_TASK 16u
typedef enum { ST7789_DMA_START, ST7789_DMA_OURS, ST7789_DMA_FOREIGN,
    ST7789_DMA_IGNORE, ST7789_DMA_CONFIG } st7789_dma_class_t;
typedef struct {
    uint32_t time_us, address, channel, sta, tsta, dmacr;
    uint32_t pc, lr, xpsr, exc_return, active, ours;
    uint32_t value, previous;
    char task[ST7789_TRACE_TASK];
} st7789_dma_event_t;
typedef struct {
    uint32_t starts, total, foreign, count, next, last_foreign_us, have_foreign, configs;
    st7789_dma_event_t events[ST7789_TRACE_EVENTS];
} st7789_dma_ring_t;
typedef struct {
    uint32_t enabled, available, used, debugen, mon_en, sdme, dauthctrl, reason;
    uint32_t handler_max_us, self_test;
    /* Self-test context: why a monitor event may not be delivered. */
    uint32_t dauthstatus, test_dhcsr, test_demcr, test_mask;
    st7789_dma_ring_t ring;
} st7789_dma_trace_t;
typedef struct {
    /* SDK callback counters stay zero when using TX-only DMA. */
    uint32_t completed, failed, canceled, csn_deassert, other, short_count;
    uint32_t jobs, tx_completed, unexpected, unexpected_bits, idle_wait_max_us, cancels;
} st7789_dma_status_t;

#define ST7789_TX_DMA_DONE UINT32_C(0x100)
/* Returns completion once, only for a live job and zero remaining bytes. */
int st7789_tx_step(st7789_dma_status_t *status, uint32_t mis, unsigned remaining, int pending);
void st7789_idle_account(st7789_dma_status_t *status, uint32_t begin_us, uint32_t end_us);
size_t st7789_dma_status_format(char *out, size_t capacity, const st7789_dma_status_t *status);
typedef struct { uint32_t boot, current, tx, rx, ready, second; } st7789_dma_priority_t;

/* Preserves reserved bits; finite eight-block bursts keep HIF eligible. */
uint32_t st7789_dma_priority_value(uint32_t boot, unsigned tx, unsigned rx, int lcd);
unsigned st7789_dma_priority_second(unsigned lcd_rx, unsigned flash_rx, int xflash, int sdk);
st7789_dma_class_t st7789_dma_classify(const st7789_dma_event_t *event,
    uint32_t cancel_begin, uint32_t cancel_end);
void st7789_dma_record(st7789_dma_ring_t *ring, st7789_dma_event_t *event,
    st7789_dma_class_t classification);
size_t st7789_dma_event_format(char *out, size_t capacity, const st7789_dma_event_t *event);
size_t st7789_dma_trace_format(char *out, size_t capacity, unsigned row, const st7789_dma_trace_t *trace);

#if CC35_DMA_TRACE
void st7789_dma_trace_init(unsigned tx, unsigned rx, uint32_t spi_base, const volatile int *active);
void st7789_dma_trace_get(st7789_dma_trace_t *out, int clear);
#endif
#endif
