#include "xflash.h"
#include "bringup.h"
#include <FreeRTOS.h>
#include <task.h>
#include <stdatomic.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t xflash_data[256];
static _Atomic int xflash_bench_running;
/* DMEM like the bench stack below: X2 adds nothing to DTCM. */
static _Atomic int xflash_exclusive_held __attribute__((section(".internalRAM.bss.xflash")));
static uint32_t xflash_bench_length, xflash_bench_repeat;
static StackType_t xflash_bench_stack[3072 / sizeof(StackType_t)]
    __attribute__((section(".internalRAM.bss.xflash"), aligned(8)));
static StaticTask_t xflash_bench_tcb;
static TaskHandle_t xflash_bench_task_handle;

static void xflash_report_error(const char *operation, int result)
{
    char text[96];
    snprintf(text, sizeof(text), "XF %serror=%s\r\n", operation, xflash_error(result));
    cc35_console_write(text);
}
static int xflash_number(const char *s, uint32_t *out)
{
    char *end;
    if (!s || !isdigit((unsigned char)*s)) { return -1; }
    /* Decimal by default; 0x explicitly selects hex (no surprising octal addresses). */
    int base = s[0] == '0' && (s[1] == 'x' || s[1] == 'X') ? 16 : 10;
    unsigned long long n = strtoull(s, &end, base);
    if (*end || end == s || n > UINT32_MAX) { return -1; }
    *out = (uint32_t)n; return 0;
}
static void xflash_dump(uint32_t a, const uint8_t *p, size_t bytes)
{
    static const char digits[] = "0123456789abcdef";
    char text[96];
    while (bytes) {
        size_t n = bytes > 32 ? 32 : bytes;
        int prefix = snprintf(text, sizeof(text), "XF DATA %06lx ", (unsigned long)a);
        for (size_t i = 0; i < n; ++i) {
            text[prefix + 2 * i] = digits[p[i] >> 4]; text[prefix + 2 * i + 1] = digits[p[i] & 15];
        }
        memcpy(text + prefix + 2 * n, "\r\n", 3);
        cc35_console_write(text);
        a += (uint32_t)n; p += n; bytes -= n;
    }
}
static void xflash_test(uint32_t a, uint32_t n, uint32_t seed, const xflash_identity_t *id)
{
    uint32_t cover = n <= UINT32_MAX - 4095u ? (n + 4095u) & ~4095u : 0;
    if (!n || !cover || (a & 4095u) || !xflash_range(id, a, cover)) { xflash_report_error("TEST ", -2); return; }
    xflash_erase_t e;
    /* Validate the entire plan before the first destructive command. */
    for (uint32_t pos = a, left = cover; left; pos += e.bytes, left -= e.bytes) {
        if (xflash_erase_next(id, pos, left, &e)) { xflash_report_error("TEST ", -5); return; }
    }
    uint32_t begin = xflash_us();
    int result = 0;
    for (uint32_t pos = a, left = cover; left && !result; pos += e.bytes, left -= e.bytes) {
        result = xflash_erase_next(id, pos, left, &e);
        if (!result) { result = xflash_erase(pos, e.bytes); }
    }
    uint32_t erase_us = xflash_us() - begin;
    begin = xflash_us();
    for (uint32_t offset = 0; offset < n && !result;) {
        size_t count = xflash_page_size(a + offset, n - offset);
        xflash_pattern(xflash_data, a + offset, count, seed);
        result = xflash_program(a + offset, xflash_data, count);
        offset += (uint32_t)count;
    }
    uint32_t prog_us = xflash_us() - begin, mismatch = 0;
    begin = xflash_us();
    int bad = 0;
    for (uint32_t offset = 0; offset < n && !result && !bad;) {
        size_t count = n - offset > sizeof(xflash_data) ? sizeof(xflash_data) : n - offset;
        result = xflash_read(a + offset, xflash_data, count);
        if (!result) { bad = xflash_verify(xflash_data, a + offset, count, seed, &mismatch); }
        offset += (uint32_t)count;
    }
    uint32_t read_us = xflash_us() - begin;
    char text[256];
    if (result) { xflash_report_error("TEST ", result); return; }
    if (bad) { snprintf(text, sizeof(text), "XF TEST error=mismatch addr=%lu errors=1\r\n", (unsigned long)mismatch); }
    else {
        snprintf(text, sizeof(text), "XF TEST ok len=%lu erase_ms=%lu prog_ms=%lu prog_kbs=%lu read_ms=%lu read_kbs=%lu errors=0\r\n",
            (unsigned long)n, (unsigned long)(erase_us / 1000), (unsigned long)(prog_us / 1000),
            (unsigned long)(prog_us ? (uint64_t)n * 1000 / prog_us : 0),
            (unsigned long)(read_us / 1000), (unsigned long)(read_us ? (uint64_t)n * 1000 / read_us : 0));
    }
    cc35_console_write(text);
}
static void xflash_bench_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        xflash_bench_t result;
        int status = xflash_benchmark(xflash_bench_length, xflash_bench_repeat, &result);
        char text[256];
        if (status) { xflash_report_error("BENCH ", status); }
        else {
            snprintf(text, sizeof(text), "XF BENCH len=%lu dtcm_kbs=%lu psram_kbs=%lu jobs=%lu retries=%lu failed=%lu hz=%lu bounce_us=%lu repeat=%lu\r\n",
                (unsigned long)xflash_bench_length, (unsigned long)result.dtcm_kbs, (unsigned long)result.psram_kbs,
                (unsigned long)result.jobs, (unsigned long)result.retries, (unsigned long)result.failed,
                (unsigned long)result.hz, (unsigned long)result.bounce_us, (unsigned long)xflash_bench_repeat);
            cc35_console_write(text);
        }
        atomic_store(&xflash_bench_running, 0);
    }
}
int xflash_exclusive_begin(void)
{
    int expected = 0;
    if (atomic_load(&xflash_bench_running)) { return -1; }
    return atomic_compare_exchange_strong(&xflash_exclusive_held, &expected, 1) ? 0 : -1;
}
void xflash_exclusive_end(void) { atomic_store(&xflash_exclusive_held, 0); }
void xflash_console_help(void)
{
    cc35_console_write("XF INFO | SFDP | READ <addr> [len<=256] | ERASE <addr> 4k|32k|64k\r\n"
        "XF TEST <addr> <len> [seed] | BENCH <len> [repeat] | CLK <hz> | STATUS\r\n");
}
int xflash_console_command(const char *line)
{
    while (isspace((unsigned char)*line)) { ++line; }
    if (toupper((unsigned char)line[0]) != 'X' || toupper((unsigned char)line[1]) != 'F' ||
        (line[2] && !isspace((unsigned char)line[2]))) { return 0; }
    char command[128];
    size_t len = strlen(line);
    if (len >= sizeof(command)) { xflash_report_error("", -7); return 1; }
    for (size_t i = 0; i <= len; ++i) { command[i] = (char)toupper((unsigned char)line[i]); }
    char *args[7]; unsigned argc = 0;
    char *p = command;
    /* Local tokenization: never share strtok's state with another task. */
    while (*p && argc < 7) {
        while (isspace((unsigned char)*p)) { ++p; }
        if (!*p) { break; }
        args[argc++] = p;
        while (*p && !isspace((unsigned char)*p)) { ++p; }
        if (*p) { *p++ = 0; }
    }
    int running = atomic_load(&xflash_bench_running);
    int status_command = argc == 2 && !strcmp(args[1], "STATUS");
    if (running && !status_command) {
        cc35_console_write("XF error=bench_busy\r\n"); return 1;
    }
    /* An asset upload or streaming playback has the flash: not even a read may interleave. */
    if (atomic_load(&xflash_exclusive_held) && !status_command) {
        cc35_console_write("XF error=busy\r\n"); return 1;
    }
    xflash_info_t info;
    int result = running && status_command ? 0 : xflash_info(&info);
    if (result) { xflash_report_error("", result); return 1; }
    uint32_t a = 0, n = 0, seed = 1;
    char text[384];
    if (argc == 2 && !strcmp(args[1], "INFO")) {
        snprintf(text, sizeof(text), "XF INFO present=1 jedec=%06lx name=%s bytes=%lu limited=%u sfdp=%u sr1=%02x sr2=%02x sr3=%02x hz=%lu dma_tx=%lu dma_rx=%lu\r\n",
            (unsigned long)info.id.jedec, info.id.name, (unsigned long)info.id.bytes, info.id.limited,
            info.id.sfdp, info.sr[0], info.sr[1], info.sr[2], (unsigned long)info.hz,
            (unsigned long)info.dma_tx, (unsigned long)info.dma_rx);
        cc35_console_write(text);
    } else if (argc == 2 && !strcmp(args[1], "STATUS")) {
        xflash_stats_t s; xflash_stats(&s);
        snprintf(text, sizeof(text), "XF STATUS transactions=%lu bytes_read=%lu bytes_programmed=%lu erases=%lu jobs=%lu retries=%lu failed=%lu timeouts=%lu guard_waits=%lu guard_max_us=%lu bounce_bytes=%lu bounce_us=%lu\r\n",
            (unsigned long)s.transactions, (unsigned long)s.bytes_read, (unsigned long)s.bytes_programmed,
            (unsigned long)s.erases, (unsigned long)s.jobs, (unsigned long)s.retries, (unsigned long)s.failed,
            (unsigned long)s.timeouts, (unsigned long)s.guard_waits, (unsigned long)s.guard_max_us,
            (unsigned long)s.bounce_bytes, (unsigned long)s.bounce_us);
        cc35_console_write(text);
    } else if (argc == 2 && !strcmp(args[1], "SFDP")) {
        result = xflash_sfdp(0, xflash_data, 8);
        size_t bytes = 8 + ((size_t)xflash_data[6] + 1) * 8, bfpt_bytes = 0;
        uint32_t bfpt_address = 0;
        if (!result && bytes <= sizeof(xflash_data)) { result = xflash_sfdp(0, xflash_data, bytes); }
        else if (!result) { result = -5; }
        if (!result) {
            xflash_dump(0, xflash_data, bytes);
            result = xflash_bfpt_location(xflash_data, bytes, &bfpt_address, &bfpt_bytes) ? -5 : 0;
        }
        if (!result) { result = xflash_sfdp(bfpt_address, xflash_data, bfpt_bytes); }
        if (!result) { xflash_dump(bfpt_address, xflash_data, bfpt_bytes); }
        if (result) { xflash_report_error("", result); }
    } else if ((argc == 3 || argc == 4) && !strcmp(args[1], "READ") && !xflash_number(args[2], &a) &&
        (argc == 3 || !xflash_number(args[3], &n))) {
        if (argc == 3) { n = 32; }
        result = n && n <= 256 ? xflash_read(a, xflash_data, n) : -7;
        if (result) { xflash_report_error("", result); } else { xflash_dump(a, xflash_data, n); }
    } else if (argc == 4 && !strcmp(args[1], "ERASE") && !xflash_number(args[2], &a)) {
        n = !strcmp(args[3], "4K") ? 4096 : !strcmp(args[3], "32K") ? 32768 : !strcmp(args[3], "64K") ? 65536 : 0;
        uint32_t begin = xflash_us();
        result = n ? xflash_erase(a, n) : -7;
        if (result) { xflash_report_error("ERASE ", result); }
        else { snprintf(text, sizeof(text), "XF ERASE ok ms=%lu\r\n", (unsigned long)((xflash_us() - begin) / 1000)); cc35_console_write(text); }
    } else if ((argc == 4 || argc == 5) && !strcmp(args[1], "TEST") &&
        !xflash_number(args[2], &a) && !xflash_number(args[3], &n) &&
        (argc == 4 || !xflash_number(args[4], &seed))) {
        xflash_test(a, n, seed, &info.id);
    } else if (argc == 3 && !strcmp(args[1], "CLK") && !xflash_number(args[2], &a)) {
        result = xflash_set_hz(a);
        if (!result) { result = xflash_info(&info); }
        if (result) { xflash_report_error("", result); }
        else { snprintf(text, sizeof(text), "XF CLK hz=%lu\r\n", (unsigned long)info.hz); cc35_console_write(text); }
    } else if ((argc == 3 || argc == 4) && !strcmp(args[1], "BENCH") &&
        !xflash_number(args[2], &n) && (argc == 3 || !xflash_number(args[3], &seed)) &&
        n && seed && seed <= 1024 && xflash_range(&info.id, 0, n)) {
        if (!xflash_bench_task_handle) {
            xflash_bench_task_handle = xTaskCreateStatic(xflash_bench_task, "xflash", sizeof(xflash_bench_stack) / sizeof(StackType_t),
                NULL, 1, xflash_bench_stack, &xflash_bench_tcb);
        }
        if (!xflash_bench_task_handle) { xflash_report_error("BENCH ", -3); return 1; }
        xflash_bench_length = n; xflash_bench_repeat = seed;
        atomic_store(&xflash_bench_running, 1);
        snprintf(text, sizeof(text), "XF BENCH start len=%lu repeat=%lu\r\n", (unsigned long)n, (unsigned long)seed);
        cc35_console_write(text);
        xTaskNotifyGive(xflash_bench_task_handle);
    } else { xflash_report_error("", -7); }
    return 1;
}
