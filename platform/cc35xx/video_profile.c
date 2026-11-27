#include "video_profile.h"
#if CC35_VIDEO_PROFILE
#include "bringup.h"
#include "lcd_buffers.h"
#include "prof.h"
#include "st7789.h"
#include <stdio.h>
#include <string.h>
#include <ti/devices/cc35xx/driverlib/dcache.h>
#include <ti/drivers/dpl/HwiP.h>

static const char *const video_profile_names[] = {
    "lz4", "skip_raw", "handoff", "spi_wait", "sleep", "swap", "prefetch"
};
static struct {
    uint64_t total[ASSET_PROFILE_COUNT];
    uint32_t maximum[ASSET_PROFILE_COUNT];
    uint32_t frames;
} video_profile_stats;

void video_profile_begin(void)
{
    memset(&video_profile_stats, 0, sizeof(video_profile_stats));
}

void video_profile_record(const uint32_t profile[ASSET_PROFILE_COUNT])
{
    ++video_profile_stats.frames;
    for (unsigned i = 0; i < ASSET_PROFILE_COUNT; ++i) {
        video_profile_stats.total[i] += profile[i];
        if (profile[i] > video_profile_stats.maximum[i]) {
            video_profile_stats.maximum[i] = profile[i];
        }
    }
}

void video_profile_report(void)
{
    char line[416];
    size_t used = (size_t)snprintf(line, sizeof(line), "ASSET VP1 frames=%lu", (unsigned long)video_profile_stats.frames);
    for (unsigned i = 0; i < ASSET_PROFILE_COUNT; ++i) {
        uint32_t average = video_profile_stats.frames ?
            (uint32_t)(video_profile_stats.total[i] / video_profile_stats.frames) : 0u;
        used += (size_t)snprintf(line + used, sizeof(line) - used, " %s_us_avg=%lu %s_us_max=%lu",
            video_profile_names[i], (unsigned long)prof_cycles_to_us(average),
            video_profile_names[i], (unsigned long)prof_cycles_to_us(video_profile_stats.maximum[i]));
    }
    cc35_console_write(line);
    cc35_console_write("\r\n");
}

static void video_profile_cold(void)
{
    uintptr_t key = HwiP_disable();
    /* Publish unrelated dirty PSRAM lines before dropping cached copies. */
    DCacheFlush();
    DCacheInvalidate();
    HwiP_restore(key);
}

static uint32_t video_profile_read(const volatile uint32_t *source)
{
    uint32_t sum = 0;
    for (unsigned i = 0; i < ASSET_BAND_BYTES / 4; ++i) { sum += source[i]; }
    return sum;
}

static void video_profile_write(volatile uint32_t *dest)
{
    for (unsigned i = 0; i < ASSET_BAND_BYTES / 4; ++i) { dest[i] = i * 0x1020304u; }
    __asm volatile ("dsb" ::: "memory");
}

static unsigned long video_profile_rate(unsigned bytes, uint32_t cycles)
{
    /* kB/s, or MB/s to three decimal places. Use cycles for small samples. */
    return cycles ? (unsigned long)((uint64_t)bytes * prof_hz() / (1000ull * cycles)) : 0;
}

int video_profile_mem(const asset_block_t *sample, uint8_t *psram)
{
    static const char *const memory[] = {"dtcm", "dmem", "psram"};
    char line[256];
    int errors = 0;
    uint8_t *buffers[3] = {(uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, 0, 0),
                           (uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, 1, 0), psram};
    for (unsigned src = 0; src < 3; ++src) {
        volatile uint32_t *words = (volatile uint32_t *)buffers[src];
        for (unsigned warm = 0; warm < 2; ++warm) {
            if (warm) { video_profile_write(words); }
            else { video_profile_cold(); }
            uint32_t begin = prof_cycles();
            video_profile_write(words);
            uint32_t write = prof_cycles() - begin;
            if (!warm) { video_profile_cold(); }
            begin = prof_cycles();
            uint32_t sum = video_profile_read(words);
            uint32_t read = prof_cycles() - begin;
            unsigned long wr = video_profile_rate(ASSET_BAND_BYTES, write);
            unsigned long rd = video_profile_rate(ASSET_BAND_BYTES, read);
            snprintf(line, sizeof(line), "MEM BENCH mem=%s cache=%s bytes=%u read_MB/s=%lu.%03lu write_MB/s=%lu.%03lu sum=%08lx\r\n",
                memory[src], warm ? "warm" : "cold", ASSET_BAND_BYTES,
                rd / 1000, rd % 1000, wr / 1000, wr % 1000, (unsigned long)sum);
            cc35_console_write(line);
        }
    }
    for (unsigned src = 0; src < 3; ++src) {
        memcpy(buffers[src], sample->data, sample->size);
        asset_block_t block = *sample;
        block.data = buffers[src];
        /* Compare identical bytes across all memory/traffic cases. */
        uint32_t expected = 0;
        for (unsigned dest = 0; dest < 2; ++dest) {
            uint8_t *output = (uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, dest, 1);
            /* Keep the same DMA source for the idle and active pair. */
            unsigned dma_mem = dest ^ 1u;
            uint16_t *dma = lcd_buffers_get(LCD_BUFFERS_BENCH, dma_mem, 1);
            memset(dma, 0, ASSET_BAND_BYTES);
            for (unsigned warm = 0; warm < 2; ++warm) {
                for (unsigned active = 0; active < 2; ++active) {
                    if (!warm) { video_profile_cold(); }
                    if (warm && asset_block_decode(&block, output, ASSET_BAND_BYTES)) { return -1; }
                    if (active && (st7789_set_window(0, 0, 240, ASSET_BAND_ROWS) ||
                        st7789_write_async(dma, ASSET_BAND_BYTES / 2, ST7789_ORDER_WIRE))) {
                        (void)st7789_wait();
                        return -1;
                    }
                    unsigned spi_start = st7789_spi_busy();
                    uint32_t begin = prof_cycles();
                    int fail = asset_block_decode(&block, output, ASSET_BAND_BYTES);
                    uint32_t cycles = prof_cycles() - begin;
                    unsigned spi_end = st7789_spi_busy();
                    uint32_t wait_begin = prof_cycles();
                    fail |= st7789_wait() != 0;
                    uint32_t wait = prof_cycles() - wait_begin;
                    uint32_t crc = asset_crc32(output, block.raw_size);
                    if (!dest && !warm && !active) { expected = crc; }
                    fail |= crc != expected;
                    errors |= fail;
                    unsigned long rate = video_profile_rate(block.raw_size, cycles);
                    snprintf(line, sizeof(line),
                        "MEM BENCH lz4 src=%s dst=%s cache=%s spi=%s input=%lu output=%lu decode_us=%lu MB/s=%lu.%03lu spi_busy=%u/%u spi_tail_us=%lu crc=%08lx error=%u\r\n",
                        memory[src], memory[dest], warm ? "warm" : "cold", active ? memory[dma_mem] : "off",
                        (unsigned long)block.size, (unsigned long)block.raw_size,
                        (unsigned long)prof_cycles_to_us(cycles), rate / 1000, rate % 1000,
                        spi_start, spi_end, (unsigned long)prof_cycles_to_us(wait), (unsigned long)crc, fail != 0);
                    cc35_console_write(line);
                }
            }
        }
    }
    return errors ? -1 : 0;
}
#endif
