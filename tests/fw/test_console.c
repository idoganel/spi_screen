#include "st7789.h"
#include "lcd_test.h"
#include "lcd_console.h"
#include "bringup.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

const st7789_config_t st7789_panel_240x240 = {240, 240, 0, 0, 0, 1, 40000000};
static st7789_config_t test_panel = {240, 240, 0, 0, 0, 1, 40000000};
static unsigned test_calls, test_frames, test_mem;
static int test_ready = 1;
static uint16_t test_color;
static lcd_test_source_t test_source;
static char test_output[1024];
#if CC35_DMA_TRACE
static int test_trace_cleared;
void st7789_dma_trace_get(st7789_dma_trace_t *trace, int clear)
{
    *trace = (st7789_dma_trace_t){0};
    trace->enabled = trace->mon_en = trace->self_test = 1;
    trace->available = trace->used = 4;
    st7789_dma_event_t event = {0};
    event.address = 0x41a01010; event.sta = 0x402;
    st7789_dma_record(&trace->ring, &event, ST7789_DMA_FOREIGN);
    test_trace_cleared = clear;
}
#endif
void st7789_timeouts(st7789_recovery_t *state, st7789_snapshot_t *snapshot)
{
    *state = (st7789_recovery_t){0}; *snapshot = (st7789_snapshot_t){0};
}
void st7789_timeout_rearm(void) { }
void st7789_timeouts_first(st7789_recovery_t *state, st7789_snapshot_t *snapshot)
{
    st7789_timeouts(state, snapshot);
}
void st7789_dma_status(st7789_dma_status_t *status)
{
    *status = (st7789_dma_status_t){12, 1, 2, 3, 4, 5, 20, 19, 2, 0x80, 7, 1};
}
void st7789_dma_priority(int mode, st7789_dma_priority_t *priority)
{
    static uint32_t current = 0x1f0f0f00;
    if (mode >= 0) { current = st7789_dma_priority_value(0x1f0f0f00, 4, 5, mode); }
    *priority = (st7789_dma_priority_t){0x1f0f0f00, current, 4, 5, 1};
}

void cc35_console_write(const char *text)
{
    size_t left = sizeof(test_output) - strlen(test_output) - 1;
    strncat_s(test_output, sizeof(test_output), text, left);
}
void cc35_memory_report(void) { ++test_mem; }
const st7789_config_t *st7789_current_panel(void) { return test_ready ? &test_panel : NULL; }
int st7789_init(const st7789_config_t *config) { test_panel = *config; ++test_calls; return 0; }
uint32_t st7789_actual_hz(void) { return test_panel.spi_hz; }
uint32_t st7789_switch_us(void) { return 12; }
static st7789_window_stats_t test_windows = {10, 20};
st7789_window_stats_t st7789_window_stats(void) { return test_windows; }
void st7789_window_stats_reset(void) { test_windows = (st7789_window_stats_t){0}; }
int st7789_set_spi_hz(uint32_t hz)
{
    ++test_calls;
    if (hz < 100000 || hz > 40000000) { return -1; }
    test_panel.spi_hz = hz;
    return 0;
}
int st7789_fill(uint16_t color) { test_color = color; ++test_calls; return 0; }
int lcd_test_draw(lcd_test_source_t source) { test_source = source; ++test_calls; return 0; }
int lcd_test_bench(unsigned frames) { test_frames = frames; ++test_calls; return frames ? 0 : -1; }
int lcd_test_raw(unsigned frames) { test_frames = frames; ++test_calls; return frames ? 0 : -1; }

static void test_command(const char *text, int success)
{
    char line[160];
    strcpy_s(line, sizeof(line), text);
    test_output[0] = 0;
    lcd_console_command(line);
    CHECK((strstr(test_output, "ERROR") == NULL) == success);
}

int main(void)
{
    unsigned before;
    test_ready = 0;
    test_command("lcd timeouts", 1);
    CHECK(strstr(test_output, "LCD TIMEOUTS count=0 recovered=0 latched=0"));
    test_command("LCD STATS", 1);
    CHECK(strstr(test_output, "LCD TIMEOUTS count=0"));
    test_command("LCD TIMEOUTS FIRST", 1);
    CHECK(strstr(test_output, "FIRST"));
    test_command("LCD DMA TRACE", 1);
#if CC35_DMA_TRACE
    CHECK(strstr(test_output, "enabled=1") && strstr(test_output, "kind=ABORT") && !test_trace_cleared);
#else
    CHECK(strstr(test_output, "enabled=0") && strstr(test_output, "build-disabled"));
#endif
    test_command("LCD DMA TRACE CLEAR", 1);
#if CC35_DMA_TRACE
    CHECK(test_trace_cleared);
#endif
    test_command("LCD DMA STATUS", 1);
#if CC35_LCD_DMA_SDK
    CHECK(strstr(test_output, "LCD DMA STATUS path=sdk completed=12 failed=1 canceled=2 csn_deassert=3 other=4 short=5"));
#else
    CHECK(strstr(test_output, "LCD DMA STATUS path=txonly jobs=20 completed=19 unexpected=2 unexpected_bits=00000080"));
    CHECK(strstr(test_output, "idle_wait_max_us=7 cancels=1 sdk_completed=12 failed=1 canceled=2"));
    CHECK(strstr(test_output, "csn_deassert=3 other=4 short=5"));
#endif
    test_command("LCD DMA PRIO LCD", 1);
    CHECK(strstr(test_output, "current=08050401"));
    test_command("LCD DMA PRIO STATUS", 1);
    CHECK(strstr(test_output, "current=08050401"));
    test_command("LCD DMA PRIO OFF", 1);
    CHECK(strstr(test_output, "current=1f0f0f00"));
    CHECK(!test_calls);
    test_ready = 1;
    test_command("help", 1);
    CHECK(strstr(test_output, "LCD SRC") && strstr(test_output, "LCD OFFSET"));
    test_command("  mEm\t", 1);
    CHECK(test_mem == 1);
    test_command("lcd init", 1);
    CHECK(strstr(test_output, "switch_us=12 windows_cmd=10 windows_continued=20"));
    test_command("lcd counters reset", 1);
    CHECK(strstr(test_output, "windows_cmd=0 windows_continued=0"));
    test_command("lcd test", 1);
    CHECK(test_source == LCD_TEST_DMEM16);
    test_command("lcd src dtcm8", 1);
    CHECK(test_source == LCD_TEST_DTCM8);
    test_command("lcd src dtcm8c", 1);
    CHECK(test_source == LCD_TEST_DTCM8C);
    test_command("lcd fill f800", 1);
    CHECK(test_color == 0xf800);
    test_command("lcd bench", 1);
    CHECK(test_frames == 30);
    test_command("lcd bench 10", 1);
    CHECK(test_frames == 10);
    test_command("lcd raw", 1);
    CHECK(test_frames == 30);
    test_command("lcd raw 100", 1);
    CHECK(test_frames == 100);
    test_command("lcd speed 20000000", 1);
    CHECK(test_panel.spi_hz == 20000000);
    test_command("lcd hz 40000000", 1);
    CHECK(test_panel.spi_hz == 40000000);
    test_command("lcd madctl 08", 1);
    CHECK(test_panel.madctl == 8);
    test_command("lcd invert 0", 1);
    CHECK(test_panel.invert == 0);
    test_command("lcd offset 0 80", 1);
    CHECK(test_panel.y_offset == 80);
    before = test_calls;
    test_command("lcd src garbage", 0);
    test_command("lcd dma trace clear extra", 0);
    test_command("lcd dma prio unknown", 0);
    test_command("lcd bench 1001", 0);
    test_command("lcd raw 1001", 0);
    test_command("lcd raw 1 extra", 0);
    test_command("lcd fill 10000", 0);
    test_command("lcd fill -1", 0);
    test_command("lcd fill f800x", 0);
    test_command("lcd madctl 100", 0);
    test_command("lcd invert 2", 0);
    test_command("lcd offset 0 321", 0);
    test_command("lcd offset 0 80 extra", 0);
    test_command("lcd speed 99999999999999999999999", 0);
    test_command("lcd test ignored arguments", 0);
    CHECK(test_calls == before);
    test_command("lcd bench 0", 0);
    test_command("lcd raw 0", 0);
    test_command("lcd speed 99999", 0);
    puts("Console case folding, commands, numeric bounds and invalid input passed");
    return 0;
}
