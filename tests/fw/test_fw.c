#include "st7789.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(void)
{
    size_t left = 57600, chunks = 0, total = 0;
    CHECK(st7789_chunk_pixels(0) == 0);
    CHECK(st7789_chunk_pixels(8191) == 8191);
    CHECK(st7789_chunk_pixels(8192) == 8191);
    CHECK(st7789_chunk_pixels(SIZE_MAX) == 8191);
    while (left) {
        size_t n = st7789_chunk_pixels(left);
        CHECK(n * 2 <= 16383);
        total += n;
        left -= n;
        ++chunks;
    }
    CHECK(total == 57600 && chunks == 8);
    CHECK(16383u / (240u * 2u) == 34);
    CHECK(ST7789_BAND_ROWS == 34 && ST7789_BAND_PIXELS * 2 == 16320);
    for (int memory = ST7789_MEMORY_OTHER; memory <= ST7789_MEMORY_DMEM; ++memory) {
        st7789_dma_plan_t wire = st7789_dma_plan((st7789_memory_t)memory, ST7789_ORDER_WIRE);
        st7789_dma_plan_t native = st7789_dma_plan((st7789_memory_t)memory, ST7789_ORDER_NATIVE);
        CHECK(wire.bits == 8);
        CHECK(wire.stage == (memory == ST7789_MEMORY_OTHER));
        CHECK(native.stage == (memory != ST7789_MEMORY_DMEM));
        CHECK(native.bits == (memory == ST7789_MEMORY_DMEM ? 16u : 8u));
    }
    CHECK(st7789_classify(0x20000000, 2, 0x20000000, 0x2000ffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_DTCM);
    CHECK(st7789_classify(0x2000fffe, 2, 0x20000000, 0x2000ffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_OTHER);
    CHECK(st7789_classify(0x2807fffe, 2, 0x20000000, 0x2000ffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_DMEM);
    CHECK(st7789_classify(0x28080000, 0, 0x20000000, 0x2000ffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_OTHER);
    CHECK(st7789_classify(0x28000db1, 2, 0x20000000, 0x2000ffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_OTHER);
    CHECK(st7789_classify(0x60000000, 2, 0x20000000, 0x2000ffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_OTHER);
    CHECK(st7789_classify(0x14000000, 2, 0x20000000, 0x2000ffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_OTHER);
    CHECK(st7789_classify(0xfffffff0, 64, 0, 0xffffffff, 0x28000db0, 0x28080000) == ST7789_MEMORY_OTHER);
    CHECK(st7789_swap_pair(0x1234abcd) == 0x3412cdab);
    for (unsigned offset = 0; offset < 2; ++offset) {
        for (size_t n = 0; n <= 9; ++n) {
            uint16_t data[12], original[12];
            for (unsigned i = 0; i < 12; ++i) { data[i] = original[i] = (uint16_t)(0x1234u + i * 233u); }
            st7789_swap_inplace(data + offset, n);
            for (unsigned i = 0; i < 12; ++i) {
                uint16_t expected = original[i];
                if (i >= offset && i < offset + n) { expected = (uint16_t)((expected << 8) | (expected >> 8)); }
                CHECK(data[i] == expected);
            }
            st7789_swap_inplace(data + offset, n);
            for (unsigned i = 0; i < 12; ++i) { CHECK(data[i] == original[i]); }
        }
    }
    CHECK(st7789_test_pixel(0, 0, 0) == 0xf800);
    CHECK(st7789_test_pixel(239, 0, 0) == 0x07e0);
    CHECK(st7789_test_pixel(0, 239, 0) == 0x001f);
    CHECK(st7789_test_pixel(239, 239, 0) == 0xffff);
    CHECK(st7789_test_pixel(0, 120, 0) == 0xffff);
    CHECK(st7789_test_pixel(239, 239, 1) == 0xffff);
    /* All paths must produce the same high-first byte sequence over a frame. */
    for (unsigned y = 0; y < 240; ++y) {
        for (unsigned x = 0; x < 240; ++x) {
            uint16_t native = st7789_test_pixel(x, y, 0), swapped = native;
            st7789_swap_inplace(&swapped, 1);
            CHECK((swapped & 255u) == (unsigned)native >> 8);
            CHECK(((unsigned)swapped >> 8) == (native & 255u));
        }
    }
    puts("Firmware splitting, address bounds, swap tails, pattern and wire order passed");
    return 0;
}
