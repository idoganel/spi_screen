#include "st7789.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(void)
{
    st7789_stream_t stream = {0};
    st7789_window_plan_t plan;
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 0, 100, 34, &plan) == 0);
    CHECK(!plan.continued && plan.stream.y == 0 && plan.stream.bottom == 240);
    stream = plan.stream;
    stream.pixels = 3400;
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 34, 100, 34, &plan) == 0 && plan.continued);
    CHECK(st7789_window_plan(&stream, 1, 240, 240, 10, 34, 100, 34, &plan) == 0 && !plan.continued);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 11, 34, 100, 34, &plan) == 0 && !plan.continued);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 34, 99, 34, &plan) == 0 && !plan.continued);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 68, 100, 34, &plan) == 0 && !plan.continued);
    ++stream.pixels;
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 34, 100, 34, &plan) == 0 && !plan.continued);
    stream.pixels = 23800;
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 238, 100, 2, &plan) == 0 && plan.continued);
    stream.pixels = 24000;
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 0, 100, 34, &plan) == 0 && !plan.continued);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 240, 100, 1, &plan) == -1);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 10, 239, 100, 2, &plan) == -1);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 239, 0, 2, 1, &plan) == -1);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 0, 0, 0, 1, &plan) == -1);
    /* A full frame must use one command then seven continuations, with no
     * implicit wrap continuation into the next frame. */
    stream.valid = 0;
    for (unsigned y = 0; y < 240; y += 34) {
        unsigned rows = y < 238 ? 34 : 2;
        CHECK(st7789_window_plan(&stream, 0, 240, 240, 0, (uint16_t)y, 240,
            (uint16_t)rows, &plan) == 0);
        CHECK(plan.continued == (y != 0));
        stream = plan.stream;
        stream.pixels += rows * 240;
    }
    CHECK(stream.pixels == 57600);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 0, 0, 240, 34, &plan) == 0 && !plan.continued);
    stream = (st7789_stream_t){5, 90, 23, 240, 23 * 10, 1};
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 5, 100, 23, 140, &plan) == 0 && plan.continued);
    CHECK(st7789_window_plan(&stream, 23, 240, 240, 5, 100, 23, 140, &plan) == 0 && !plan.continued);
    CHECK(st7789_window_plan(&stream, 0, 240, 240, 5, 89, 23, 10, &plan) == 0 && !plan.continued);
    for (unsigned reason = ST7789_INVALID_COMMAND; reason <= ST7789_INVALID_SHORT_WRITE; ++reason) {
        stream = (st7789_stream_t){0, 0, 240, 240, 8160, 1};
        st7789_stream_invalidate(&stream, (st7789_invalidation_t)reason);
        CHECK(st7789_window_plan(&stream, 0, 240, 240, 0, 34, 240, 34, &plan) == 0 && !plan.continued);
    }
    {
        unsigned budget = 3;
        CHECK(st7789_poll_step(&budget, 0, 1, 0) == ST7789_POLL_AGAIN);
        CHECK(st7789_poll_step(&budget, 1, 0, 0) == ST7789_POLL_AGAIN);
        CHECK(st7789_poll_step(&budget, 1, 1, 1) == ST7789_POLL_AGAIN);
        CHECK(budget == 0);
        CHECK(st7789_poll_step(&budget, 0, 1, 0) == ST7789_POLL_ERROR);
        CHECK(st7789_poll_step(&budget, 1, 1, 0) == ST7789_POLL_DONE);
        budget = ST7789_POLL_LIMIT;
        for (unsigned i = 0; i < ST7789_POLL_LIMIT; ++i) {
            CHECK(st7789_poll_step(&budget, 0, 0, 1) == ST7789_POLL_AGAIN);
        }
        CHECK(st7789_poll_step(&budget, 1, 0, 1) == ST7789_POLL_ERROR);
    }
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
