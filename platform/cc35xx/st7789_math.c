#include "st7789_math.h"

static int st7789_contains(uintptr_t address, size_t bytes, uintptr_t begin, uintptr_t end)
{
    return address >= begin && address < end && bytes <= end - address;
}

st7789_memory_t st7789_classify(uintptr_t address, size_t bytes,
    uintptr_t dtcm_begin, uintptr_t dtcm_end, uintptr_t dmem_begin, uintptr_t dmem_end)
{
    if ((address & 1u) != 0) { return ST7789_MEMORY_OTHER; }
    if (st7789_contains(address, bytes, dmem_begin, dmem_end)) { return ST7789_MEMORY_DMEM; }
    if (st7789_contains(address, bytes, dtcm_begin, dtcm_end)) { return ST7789_MEMORY_DTCM; }
    return ST7789_MEMORY_OTHER;
}

size_t st7789_chunk_pixels(size_t remaining)
{
    return remaining > 16382u / 2u ? 16382u / 2u : remaining;
}

st7789_dma_plan_t st7789_dma_plan(st7789_memory_t memory, st7789_order_t order)
{
    st7789_dma_plan_t plan;
    plan.stage = memory == ST7789_MEMORY_OTHER ||
        (memory == ST7789_MEMORY_DTCM && order == ST7789_ORDER_NATIVE);
    plan.bits = !plan.stage && order == ST7789_ORDER_NATIVE ? 16u : 8u;
    return plan;
}

uint32_t st7789_swap_pair(uint32_t word)
{
    return ((word & UINT32_C(0x00ff00ff)) << 8) | ((word & UINT32_C(0xff00ff00)) >> 8);
}

uint16_t st7789_test_pixel(unsigned x, unsigned y, int gradient)
{
    static const uint16_t bars[] = {0xf800, 0x07e0, 0x001f, 0xffff, 0};
    if (gradient) {
        return (uint16_t)(((x * 31u / 239u) << 11) |
                          ((y * 63u / 239u) << 5) | ((x + y) * 31u / 478u));
    }
    if (x < 12 && y < 12) { return 0xf800; }
    if (x >= 228 && y < 12) { return 0x07e0; }
    if (x < 12 && y >= 228) { return 0x001f; }
    if (x >= 228 && y >= 228) { return 0xffff; }
    if (x == 0 || y == 0 || x == 239 || y == 239) { return 0xffff; }
    return bars[x * 5u / 240u];
}
