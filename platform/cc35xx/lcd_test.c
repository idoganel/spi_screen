/* Adapted from doom_cc35 lcd_test.c band rendering/Power policy handling. */
#include "lcd_test.h"
#include "st7789.h"
#include "bringup.h"
#include "prof.h"
#include "lcd_buffers.h"
#include <stdio.h>
#include <ti/drivers/Power.h>

#define LCD_TEST_ROWS ST7789_BAND_ROWS
#define LCD_TEST_PIXELS ST7789_BAND_PIXELS

const char *lcd_test_source_name(lcd_test_source_t source)
{
    static const char *names[] = {"dmem16", "dtcm8", "dtcm8c"};
    return names[source];
}

static int lcd_test_frame(lcd_test_source_t source, int gradient,
                          uint64_t *render_cycles, uint64_t *swap_cycles)
{
    unsigned band = 0;
    if (st7789_set_window(0, 0, ST7789_WIDTH, ST7789_HEIGHT) != 0) { return -1; }
    for (unsigned y0 = 0; y0 < ST7789_HEIGHT; y0 += LCD_TEST_ROWS, ++band) {
        unsigned rows = ST7789_HEIGHT - y0;
        uint16_t *out = lcd_buffers_get(LCD_BUFFERS_BENCH, source == LCD_TEST_DMEM16, band & 1u);
        uint32_t start;
        if (rows > LCD_TEST_ROWS) { rows = LCD_TEST_ROWS; }
        start = prof_cycles();
        for (unsigned y = 0; y < rows; ++y) {
            for (unsigned x = 0; x < ST7789_WIDTH; ++x) {
                uint16_t color = st7789_test_pixel(x, y0 + y, gradient);
                /* Model a renderer writing wire order directly, without a
                 * separate buffer pass, for the dtcm8 path. */
                out[y * ST7789_WIDTH + x] = source == LCD_TEST_DTCM8 ?
                    (uint16_t)((color << 8) | (color >> 8)) : color;
            }
        }
        *render_cycles += prof_cycles() - start;
        if (source == LCD_TEST_DTCM8C) {
            start = prof_cycles();
            st7789_swap_inplace(out, rows * ST7789_WIDTH);
            *swap_cycles += prof_cycles() - start;
        }
        /* The other buffer is still in flight during render/swap above.
         * Drain before submitting: one SDK transaction at a time. */
        if (st7789_wait() != 0 || st7789_write_async(out, rows * ST7789_WIDTH,
                source == LCD_TEST_DMEM16 ? ST7789_ORDER_NATIVE : ST7789_ORDER_WIRE) != 0) {
            (void)st7789_wait();
            return -1;
        }
    }
    return st7789_wait();
}

int lcd_test_draw(lcd_test_source_t source)
{
    uint64_t render = 0, swap = 0;
    int status;
    if (lcd_buffers_claim(LCD_BUFFERS_BENCH) != 0) { return -1; }
    status = lcd_test_frame(source, 0, &render, &swap);
    lcd_buffers_release(LCD_BUFFERS_BENCH);
    return status;
}

int lcd_test_bench(unsigned frames)
{
    char line[256];
    bool policy;
    int status = 0;
    if (frames == 0 || frames > 1000 || prof_hz() == 0) { return -1; }
    if (lcd_buffers_claim(LCD_BUFFERS_BENCH) != 0) { return -1; }
    /* Tickless idle/power sleep would invalidate SysTick/DWT while waiting
     * for DMA. Restore the original policy on both success and failure. */
    policy = Power_disablePolicy();
    cc35_delay_ms(2);
    for (unsigned mode = 0; mode < 3 && status == 0; ++mode) {
        uint64_t total = 0, render = 0, swap = 0, switches = 0;
        for (unsigned frame = 0; frame < frames; ++frame) {
            uint32_t start = prof_cycles();
            status = lcd_test_frame((lcd_test_source_t)mode, 1, &render, &swap);
            total += prof_cycles() - start;
            switches += st7789_switch_us();
            if (status != 0) { break; }
        }
        if (status == 0) {
            uint32_t us = (uint32_t)(total * 1000000u / prof_hz() / frames);
            uint32_t rate = us ? (uint32_t)(UINT64_C(115200000) / us) : 0;
            snprintf(line, sizeof(line),
                "BENCH %s frames=%u band_rows=%u frame_us=%lu MB/s=%lu.%03lu render_us=%lu swap_us=%lu switch_us=%lu actual_hz=%lu\r\n",
                lcd_test_source_name((lcd_test_source_t)mode), frames, LCD_TEST_ROWS,
                (unsigned long)us, (unsigned long)(rate / 1000u), (unsigned long)(rate % 1000u),
                (unsigned long)(render * 1000000u / prof_hz() / frames),
                (unsigned long)(swap * 1000000u / prof_hz() / frames),
                (unsigned long)(switches / frames), (unsigned long)st7789_actual_hz());
            cc35_console_write(line);
        }
    }
    if (policy) { Power_enablePolicy(); }
    lcd_buffers_release(LCD_BUFFERS_BENCH);
    return status;
}

int lcd_test_raw(unsigned frames)
{
    char line[320];
    bool policy;
    int status = 0;
    if (frames == 0 || frames > 1000 || prof_hz() == 0) { return -1; }
    if (lcd_buffers_claim(LCD_BUFFERS_BENCH) != 0) { return -1; }
    policy = Power_disablePolicy();
    cc35_delay_ms(2);
    for (unsigned mode = 0; mode < 3 && status == 0; ++mode) {
        st7789_order_t order = mode == LCD_TEST_DMEM16 ? ST7789_ORDER_NATIVE : ST7789_ORDER_WIRE;
        /* No rendering or conversion is charged to transport. dtcm8c uses
         * the same wire-order payload as dtcm8 after this one-time swap. */
        for (unsigned band = 0; band < 2; ++band) {
            uint16_t *out = lcd_buffers_get(LCD_BUFFERS_BENCH, mode == LCD_TEST_DMEM16, band);
            for (unsigned i = 0; i < LCD_TEST_PIXELS; ++i) {
                uint16_t color = st7789_test_pixel(i % ST7789_WIDTH, i / ST7789_WIDTH, 1);
                out[i] = mode == LCD_TEST_DTCM8 ? (uint16_t)((color << 8) | (color >> 8)) : color;
            }
            if (mode == LCD_TEST_DTCM8C) { st7789_swap_inplace(out, LCD_TEST_PIXELS); }
        }
        for (unsigned per_band = 0; per_band < 2 && status == 0; ++per_band) {
            uint64_t total = 0, windows = 0, switches = 0;
            unsigned calls = 0;
            for (unsigned frame = 0; frame < frames && status == 0; ++frame) {
                unsigned band = 0;
                uint32_t start = prof_cycles();
                for (unsigned y = 0; y < ST7789_HEIGHT; y += LCD_TEST_ROWS, ++band) {
                    unsigned rows = ST7789_HEIGHT - y;
                    uint16_t *out = lcd_buffers_get(LCD_BUFFERS_BENCH, mode == LCD_TEST_DMEM16, band & 1u);
                    if (rows > LCD_TEST_ROWS) { rows = LCD_TEST_ROWS; }
                    /* Exclude the previous DMA's wire time from window_us. */
                    if (st7789_wait() != 0) { status = -1; break; }
                    if (per_band || y == 0) {
                        uint32_t window_start = prof_cycles();
                        status = st7789_set_window(0, (uint16_t)(per_band ? y : 0), ST7789_WIDTH,
                            (uint16_t)(per_band ? rows : ST7789_HEIGHT));
                        windows += prof_cycles() - window_start;
                        switches += st7789_switch_us();
                        ++calls;
                        if (status != 0) { break; }
                    }
                    {
                        uint32_t before = st7789_switch_us();
                        status = st7789_write_async(out, rows * ST7789_WIDTH, order);
                        switches += st7789_switch_us() - before;
                    }
                    if (status != 0) { break; }
                }
                if (st7789_wait() != 0) { status = -1; }
                total += prof_cycles() - start;
            }
            if (status == 0) {
                uint32_t us = (uint32_t)(total * 1000000u / prof_hz() / frames);
                uint32_t rate = us ? (uint32_t)(UINT64_C(115200000) / us) : 0;
                uint32_t hz = st7789_actual_hz();
                uint32_t pct = us && hz ? (uint32_t)(UINT64_C(115200) * 8 * UINT64_C(10000000000) / hz / us) : 0;
                snprintf(line, sizeof(line),
                    "RAW %s win=%s frames=%u frame_us=%lu MB/s=%lu.%03lu wire_pct=%lu.%02lu window_us=%lu switch_us=%lu actual_hz=%lu\r\n",
                    lcd_test_source_name((lcd_test_source_t)mode), per_band ? "band" : "frame", frames,
                    (unsigned long)us, (unsigned long)(rate / 1000u), (unsigned long)(rate % 1000u),
                    (unsigned long)(pct / 100u), (unsigned long)(pct % 100u),
                    (unsigned long)(windows * 1000000u / prof_hz() / calls),
                    (unsigned long)(switches / frames), (unsigned long)hz);
                cc35_console_write(line);
            }
        }
    }
    if (policy) { Power_enablePolicy(); }
    lcd_buffers_release(LCD_BUFFERS_BENCH);
    return status;
}
