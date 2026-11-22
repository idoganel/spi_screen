#include "lcd_console.h"
#include "lcd_test.h"
#include "st7789.h"
#include "bringup.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void lcd_console_help(void)
{
    cc35_console_write("HELP | MEM | LCD INIT | LCD TEST | LCD FILL <rgb565hex>\r\n"
        "LCD SRC dmem16|dtcm8|dtcm8c | LCD BENCH [frames=30,1..1000]\r\n"
        "LCD RAW [frames=30,1..1000]\r\n"
        "LCD COUNTERS RESET | LCD STATS | LCD TIMEOUTS [FIRST]\r\n"
        "LCD DMA TRACE [clear] | LCD DMA STATUS | LCD DMA PRIO off|lcd|status\r\n"
        "LCD MADCTL <hex> | LCD INVERT 0|1 | LCD OFFSET <x> <y>\r\n"
        "LCD SPEED <hz=100000..40000000>\r\n"
        "LCD HZ <hz> (alias of SPEED)\r\n");
#if CC35_FLASH_RADIO_TEST
    cc35_console_write("FLASH STRESS <passes> [sectors] [gap_ms] [chunk] | READ <passes> [sectors] | STATUS | STOP\r\n");
#endif
}

int lcd_console_diagnostics(const char *line)
{
    char command[40];
    unsigned used = 0;
    while (isspace((unsigned char)*line)) { ++line; }
    while (*line && used + 1 < sizeof(command)) {
        command[used++] = (char)toupper((unsigned char)*line++);
    }
    command[used] = 0;
    while (used && isspace((unsigned char)command[used - 1])) { command[--used] = 0; }
    if (*line) { return 0; }
    char text[384];
    if (!strcmp(command, "LCD DMA STATUS")) {
        st7789_dma_status_t status;
        st7789_dma_status(&status);
        if (st7789_dma_status_format(text, sizeof(text), &status)) { cc35_console_write(text); }
#if CC35_XFLASH
        st7789_dma_priority_t priority;
        st7789_dma_priority(-1, &priority);
        snprintf(text, sizeof(text), "LCD DMA SLOTS first=%lu second=%lu\r\n",
            (unsigned long)((priority.current >> 8) & 15u), (unsigned long)((priority.current >> 16) & 15u));
        cc35_console_write(text);
#endif
        return 1;
    }
    if (!strcmp(command, "LCD DMA TRACE") || !strcmp(command, "LCD DMA TRACE CLEAR")) {
#if CC35_DMA_TRACE
        static st7789_dma_trace_t trace;
        st7789_dma_trace_get(&trace, !strcmp(command, "LCD DMA TRACE CLEAR"));
        for (unsigned row = 0; row <= trace.ring.count; ++row) {
            if (st7789_dma_trace_format(text, sizeof(text), row, &trace)) { cc35_console_write(text); }
        }
#else
        cc35_console_write("LCD DMA TRACE enabled=0 comparators=0/0 C_DEBUGEN=unread MON_EN=unread starts=0 aborts=0 foreign=0 reason=build-disabled\r\n");
#endif
        return 1;
    }
    int mode = !strcmp(command, "LCD DMA PRIO LCD") ? 1 : !strcmp(command, "LCD DMA PRIO OFF") ? 0 : -1;
    if (mode >= 0 || !strcmp(command, "LCD DMA PRIO STATUS")) {
        st7789_dma_priority_t priority;
        st7789_dma_priority(mode, &priority);
        snprintf(text, sizeof(text), "LCD DMA PRIO ready=%lu boot=%08lx current=%08lx tx=%lu rx=%lu "
            "enable=%lu first=%lu second=%lu maxblocks=%lu\r\n",
            (unsigned long)priority.ready, (unsigned long)priority.boot, (unsigned long)priority.current,
            (unsigned long)priority.tx, (unsigned long)priority.rx, (unsigned long)(priority.current & 1u),
            (unsigned long)((priority.current >> 8) & 15u), (unsigned long)((priority.current >> 16) & 15u),
            (unsigned long)((priority.current >> 24) & 31u));
        cc35_console_write(text);
        return 1;
    }
    int first = !strcmp(command, "LCD TIMEOUTS FIRST");
    if (strcmp(command, "LCD STATS") && strcmp(command, "LCD TIMEOUTS") && !first) { return 0; }
    /* Console-owned copies: never format/UART-write under an IRQ mask, and
     * never ask LVGL to pause just to inspect a failed display. */
    static st7789_snapshot_t snapshot;
    st7789_recovery_t state;
    if (first) { st7789_timeouts_first(&state, &snapshot); }
    else { st7789_timeouts(&state, &snapshot); }
    if (first) { cc35_console_write("LCD TIMEOUTS FIRST (lifetime counters, first job/registers)\r\n"); }
    unsigned rows = state.timeouts ? ST7789_DIAG_REGS + 3 : 1;
#if CC35_DMA_TRACE
    if (state.timeouts) { rows += 2u + snapshot.trace.ring.count; }
#endif
    for (unsigned row = 0; row < rows; ++row) {
        if (st7789_snapshot_format(text, sizeof(text), row, &state, &snapshot)) { cc35_console_write(text); }
    }
    return 1;
}

static int lcd_console_number(const char *text, int base, unsigned maximum, unsigned *value)
{
    char *end;
    unsigned long n;
    if (!text || !isxdigit((unsigned char)*text)) { return -1; }
    n = strtoul(text, &end, base);
    if (*end || n > maximum) { return -1; }
    *value = (unsigned)n;
    return 0;
}

void lcd_console_command(char *line)
{
    if (lcd_console_diagnostics(line)) { return; }
    char *args[6], *token;
    unsigned argc = 0, a = 0, b = 0;
    int status = -1;
    char report[256];
    const st7789_config_t *current = st7789_current_panel();
    st7789_config_t config = current ? *current : st7789_panel_240x240;
    for (char *p = line; *p; ++p) { *p = (char)toupper((unsigned char)*p); }
    for (token = strtok(line, " \t"); token && argc < 6; token = strtok(NULL, " \t")) {
        args[argc++] = token;
    }
    if (!argc) { return; }
    if (argc == 1 && strcmp(args[0], "HELP") == 0) { lcd_console_help(); return; }
    if (argc == 1 && strcmp(args[0], "MEM") == 0) { cc35_memory_report(); return; }
    if (argc >= 2 && strcmp(args[0], "LCD") == 0) {
        if (argc == 3 && strcmp(args[1], "COUNTERS") == 0 && strcmp(args[2], "RESET") == 0) {
            st7789_window_stats_reset();
            status = 0;
        } else if (argc == 2 && strcmp(args[1], "INIT") == 0) {
            st7789_timeout_rearm();
            status = st7789_init(&st7789_panel_240x240);
        } else if (argc == 2 && strcmp(args[1], "TEST") == 0) {
            status = lcd_test_draw(LCD_TEST_DMEM16);
        } else if (argc == 3 && strcmp(args[1], "FILL") == 0 &&
                   lcd_console_number(args[2], 16, 65535, &a) == 0) {
            status = st7789_fill((uint16_t)a);
        } else if (argc == 3 && strcmp(args[1], "SRC") == 0) {
            const char *names[] = {"DMEM16", "DTCM8", "DTCM8C"};
            for (unsigned mode = 0; mode < 3; ++mode) {
                if (strcmp(args[2], names[mode]) == 0) { status = lcd_test_draw((lcd_test_source_t)mode); }
            }
        } else if ((argc == 2 || argc == 3) && strcmp(args[1], "BENCH") == 0) {
            a = 30;
            if (argc == 2 || lcd_console_number(args[2], 10, 1000, &a) == 0) { status = lcd_test_bench(a); }
        } else if ((argc == 2 || argc == 3) && strcmp(args[1], "RAW") == 0) {
            a = 30;
            if (argc == 2 || lcd_console_number(args[2], 10, 1000, &a) == 0) { status = lcd_test_raw(a); }
        } else if (argc == 3 && (strcmp(args[1], "SPEED") == 0 || strcmp(args[1], "HZ") == 0) &&
                   lcd_console_number(args[2], 10, 40000000, &a) == 0) {
            status = st7789_set_spi_hz(a);
        } else if (argc == 3 && strcmp(args[1], "MADCTL") == 0 &&
                   lcd_console_number(args[2], 16, 255, &a) == 0) {
            config.madctl = (uint8_t)a;
            status = st7789_init(&config);
        } else if (argc == 3 && strcmp(args[1], "INVERT") == 0 &&
                   lcd_console_number(args[2], 10, 1, &a) == 0) {
            config.invert = (uint8_t)a;
            status = st7789_init(&config);
        } else if (argc == 4 && strcmp(args[1], "OFFSET") == 0 &&
                   lcd_console_number(args[2], 10, 320, &a) == 0 &&
                   lcd_console_number(args[3], 10, 320, &b) == 0) {
            config.x_offset = (uint16_t)a;
            config.y_offset = (uint16_t)b;
            status = st7789_init(&config);
        }
    }
    current = st7789_current_panel();
    if (status || !current) {
        cc35_console_write("ERROR invalid command/parameters or LCD transfer failed; HELP / LCD INIT\r\n");
        return;
    }
    st7789_window_stats_t windows = st7789_window_stats();
    snprintf(report, sizeof(report), "LCD OK 240x240 madctl=%02x invert=%u offset=%u,%u actual_hz=%lu switch_us=%lu windows_cmd=%lu windows_continued=%lu\r\n",
        current->madctl, current->invert, current->x_offset, current->y_offset,
        (unsigned long)st7789_actual_hz(), (unsigned long)st7789_switch_us(),
        (unsigned long)windows.windows_cmd, (unsigned long)windows.windows_continued);
    cc35_console_write(report);
}
