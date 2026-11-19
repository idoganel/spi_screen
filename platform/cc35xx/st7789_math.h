#ifndef ST7789_MATH_H
#define ST7789_MATH_H
#include <stddef.h>
#include <stdint.h>
#define ST7789_WIDTH 240u
#define ST7789_HEIGHT 240u
typedef enum { ST7789_ORDER_NATIVE, ST7789_ORDER_WIRE } st7789_order_t;
typedef enum { ST7789_MEMORY_OTHER, ST7789_MEMORY_DTCM, ST7789_MEMORY_DMEM } st7789_memory_t;
typedef struct { unsigned bits; int stage; } st7789_dma_plan_t;
st7789_memory_t st7789_classify(uintptr_t address, size_t bytes,
    uintptr_t dtcm_begin, uintptr_t dtcm_end, uintptr_t dmem_begin, uintptr_t dmem_end);
st7789_dma_plan_t st7789_dma_plan(st7789_memory_t memory, st7789_order_t order);
#define ST7789_BAND_ROWS (16383u / (ST7789_WIDTH * 2u))
#define ST7789_BAND_PIXELS (ST7789_WIDTH * ST7789_BAND_ROWS)
size_t st7789_chunk_pixels(size_t remaining);
uint32_t st7789_swap_pair(uint32_t word);
uint16_t st7789_test_pixel(unsigned x, unsigned y, int gradient);

typedef struct {
    uint16_t x, y, width, bottom;
    size_t pixels;
    int valid;
} st7789_stream_t;
typedef enum {
    ST7789_INVALID_COMMAND, ST7789_INVALID_INIT, ST7789_INVALID_HZ,
    ST7789_INVALID_FILL, ST7789_INVALID_ERROR, ST7789_INVALID_REOPEN,
    ST7789_INVALID_SHORT_WRITE, ST7789_INVALID_TIMEOUT
} st7789_invalidation_t;
typedef struct {
    int continued;
    st7789_stream_t stream;
} st7789_window_plan_t;
void st7789_stream_invalidate(st7789_stream_t *stream, st7789_invalidation_t reason);
int st7789_window_plan(const st7789_stream_t *stream, size_t remaining,
    uint16_t panel_width, uint16_t panel_height, uint16_t x, uint16_t y,
    uint16_t width, uint16_t height, st7789_window_plan_t *plan);

/* Portable poll policy, shared with register-level driver tests. */
#define ST7789_POLL_LIMIT 1048576u
typedef enum { ST7789_POLL_ERROR = -1, ST7789_POLL_DONE, ST7789_POLL_AGAIN } st7789_poll_t;
st7789_poll_t st7789_poll_step(unsigned *budget, int rx_empty, int tx_empty, int busy);
#endif
