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
#endif
