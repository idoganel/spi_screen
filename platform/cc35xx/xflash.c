#include "xflash.h"
#include "spi0_guard.h"
#include "bringup.h"
#if defined(XFLASH_HOST_TEST)
#include "xflash_fake.h"
#else
#include <FreeRTOS.h>
#include <task.h>
#include <semphr.h>
#include <ti/drivers/GPIO.h>
#include <ti/drivers/SPI.h>
#include <ti/drivers/spi/SPIWFF3DMA.h>
#include <ti/drivers/dpl/ClockP.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_spi.h>
#include <ti/devices/cc35xx/inc/hw_systim.h>
#include "ti_drivers_config.h"
#endif
#include <stdio.h>
#include <string.h>

static SPI_Handle xflash_spi;
static StaticSemaphore_t xflash_lock_storage;
static SemaphoreHandle_t xflash_lock;
static xflash_info_t xflash_device;
static xflash_stats_t xflash_counters;
/* DMEM, not DTCM: 8-bit SPI DMA works from either (chip-limits #1), the flash wire
 * (<=5 MB/s) is far below DMEM speed, and DTCM headroom belongs to the LCD/LVGL. */
static uint8_t xflash_bounce[4096] __attribute__((section(".internalRAM.bss.xflash"), aligned(32)));
static uint8_t xflash_page[256];
static uint8_t xflash_command_bytes[8], xflash_response_bytes[8];
static uint8_t xflash_header[256], xflash_bfpt[256];
extern unsigned char st7789_dtcm_begin[], st7789_dtcm_end[], st7789_dmem_begin[], st7789_dmem_end[];

uint32_t xflash_us(void) { return HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U); }
const char *xflash_error(int e)
{
    switch (e) {
    case 0: return "none";
    case -1: return "absent";
    case -2: return "range";
    case -3: return "transfer";
    case -4: return "timeout";
    case -5: return "unsupported";
    case -6: return "dma_memory";
    default: return "parameters";
    }
}
static int xflash_internal(const void *p, size_t n)
{
#if defined(XFLASH_HOST_TEST)
    return xflash_fake_internal(p, n);
#else
    uintptr_t a = (uintptr_t)p;
    uintptr_t lo = (uintptr_t)st7789_dtcm_begin, hi = (uintptr_t)st7789_dtcm_end;
    if (a >= lo && a <= hi && n <= hi - a) { return 1; }
    lo = (uintptr_t)st7789_dmem_begin; hi = (uintptr_t)st7789_dmem_end;
    return a >= lo && a <= hi && n <= hi - a;
#endif
}
static void xflash_select(void *context, int active)
{
    (void)context;
    GPIO_write(CONFIG_GPIO_XFLASH_CS, active ? 0 : 1);
    /* Meet tSHSL even at the slowest allowed clock and after short commands. */
    if (!active) { ClockP_usleep(1); }
}
static int xflash_exchange(void *context, const void *tx, void *rx, size_t n)
{
    (void)context;
    /* The console task's heap-allocated stack is in PSRAM with Wi-Fi enabled.
     * Core command bytes and local status/ID results must CPU-stage as well. */
    if (tx && !xflash_internal(tx, n)) {
        if (n > sizeof(xflash_command_bytes)) { return -6; }
        memcpy(xflash_command_bytes, tx, n); tx = xflash_command_bytes;
    }
    void *copy_back = NULL;
    if (rx && !xflash_internal(rx, n)) {
        if (n > sizeof(xflash_response_bytes)) { return -6; }
        copy_back = rx; rx = xflash_response_bytes;
    }
    SPI_Transaction t = {0};
    t.txBuf = (void *)tx; t.rxBuf = rx; t.count = n;
    ++xflash_counters.jobs;
    uint32_t begin = xflash_us();
    if (!SPI_transfer(xflash_spi, &t) || t.status != SPI_TRANSFER_COMPLETED || t.count != n) {
        ++xflash_counters.failed;
        if (xflash_us() - begin >= 250000) { ++xflash_counters.timeouts; }
        return -3;
    }
    if (copy_back) { memcpy(copy_back, rx, n); }
    return 0;
}
static const xflash_io_t xflash_io = {NULL, xflash_select, xflash_exchange};
static void xflash_guard(void)
{
    uint32_t wait = spi0_guard_take();
    if (wait) { ++xflash_counters.guard_waits; }
    if (wait > xflash_counters.guard_max_us) { xflash_counters.guard_max_us = wait; }
}
static int xflash_transaction(uint8_t op, uint32_t a, int addressed, int dummy,
    const void *tx, void *rx, size_t n)
{
    if (!xflash_spi) { return -3; }
    xflash_guard();
    ++xflash_counters.transactions;
    int result = xflash_command(&xflash_io, op, a, addressed, dummy, tx, rx, n);
    spi0_guard_give();
    return result;
}
static int xflash_status(unsigned which, uint8_t *value)
{
    static const uint8_t commands[] = {0x05, 0x35, 0x15};
    return xflash_transaction(commands[which], 0, 0, 0, NULL, value, 1);
}
static int xflash_open(uint32_t hz)
{
    SPI_Params p;
    xflash_guard();
    if (xflash_spi) { SPI_close(xflash_spi); xflash_spi = NULL; }
    SPI_Params_init(&p);
    p.mode = SPI_CONTROLLER; p.transferMode = SPI_MODE_BLOCKING;
    p.frameFormat = SPI_POL0_PHA0; p.dataSize = 8; p.bitRate = hz;
    /* Worst job at 1 MHz is 132 ms. SPI/SemaphoreP uses ClockP ticks. */
    uint32_t tick_us = ClockP_getSystemTickPeriod();
    p.transferTimeout = (250000u + tick_us - 1) / tick_us;
    xflash_spi = SPI_open(CONFIG_SPI_XFLASH, &p);
    xflash_device.hz = 0;
    if (xflash_spi) {
        const SPIWFF3DMA_HWAttrs *attrs = xflash_spi->hwAttrs;
        ClockP_FreqHz cpu;
        ClockP_getCpuFreq(&cpu);
        uint32_t presc = ((HWREG(attrs->baseAddr + SPI_O_CLKCFG0) & SPI_CLKCFG0_PRESC_M) >> SPI_CLKCFG0_PRESC_S) + 1;
        uint32_t scr = ((HWREG(attrs->baseAddr + SPI_O_CLKCFG1) & SPI_CLKCFG1_SCR_M) >> SPI_CLKCFG1_SCR_S) + 1;
        xflash_device.hz = cpu.lo / 2 / presc / (2 * scr);
        xflash_device.dma_tx = attrs->txDmaChannel; xflash_device.dma_rx = attrs->rxDmaChannel;
    }
    spi0_guard_give();
    return xflash_spi ? 0 : -3;
}

void xflash_probe(void)
{
    /* Boot calls once, before publishing APIs to other tasks. */
    uint32_t begin = xflash_us();
    xflash_lock = xSemaphoreCreateMutexStatic(&xflash_lock_storage);
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    GPIO_write(CONFIG_GPIO_XFLASH_CS, 1);
    uint8_t id[3] = {0xff, 0xff, 0xff};
    int result = xflash_open(20000000);
    if (!result) {
        result = xflash_transaction(0xab, 0, 0, 0, NULL, NULL, 0);
        ClockP_usleep(50);
    }
    if (!result) { result = xflash_transaction(0x66, 0, 0, 0, NULL, NULL, 0); }
    if (!result) { result = xflash_transaction(0x99, 0, 0, 0, NULL, NULL, 0); ClockP_usleep(50); }
    if (!result) { result = xflash_transaction(0x9f, 0, 0, 0, NULL, id, sizeof(id)); }
    xflash_identify(&xflash_device.id, id, NULL, 0);
    if (result) { xflash_device.id.present = 0; }
    if (xflash_device.id.present) {
        result = xflash_transaction(0x5a, 0, 1, 1, NULL, xflash_header, 8);
        size_t header_bytes = 8 + ((size_t)xflash_header[6] + 1) * 8;
        uint32_t address = 0;
        size_t bytes = 0;
        if (!result && header_bytes <= sizeof(xflash_header) &&
            !xflash_transaction(0x5a, 8, 1, 1, NULL, xflash_header + 8, header_bytes - 8) &&
            !xflash_bfpt_location(xflash_header, header_bytes, &address, &bytes) &&
            !xflash_transaction(0x5a, address, 1, 1, NULL, xflash_bfpt, bytes)) {
            xflash_identify(&xflash_device.id, id, xflash_bfpt, bytes);
        }
    } else if (xflash_spi) {
        /* Leave no SPI0 IRQ/power activity behind when no flash is fitted. */
        xflash_guard(); SPI_close(xflash_spi); xflash_spi = NULL; spi0_guard_give();
    }
    char text[160];
    if (xflash_device.id.present) {
        snprintf(text, sizeof(text), "XF PROBE present=1 jedec=%06lx bytes=%lu hz=%lu ms=%lu\r\n",
            (unsigned long)xflash_device.id.jedec, (unsigned long)xflash_device.id.bytes,
            (unsigned long)xflash_device.hz, (unsigned long)((xflash_us() - begin) / 1000));
    } else {
        snprintf(text, sizeof(text), "XF PROBE present=0 jedec=%06lx\r\n", (unsigned long)xflash_device.id.jedec);
    }
    (void)xSemaphoreGive(xflash_lock);
    cc35_console_write(text);
}
static int xflash_check(uint32_t a, size_t n)
{
    if (!xflash_device.id.present) { return -1; }
    return xflash_range(&xflash_device.id, a, n) ? 0 : -2;
}
static int xflash_read_locked(uint32_t a, void *dst, size_t n)
{
    int result = xflash_check(a, n);
    if (!result && !xflash_internal(dst, n)) { result = -6; }
    if (result || !n) { return result; }
    result = xflash_transaction(0x0b, a, 1, 1, NULL, dst, n);
    if (result == -3) {
        ++xflash_counters.retries;
        result = xflash_transaction(0x0b, a, 1, 1, NULL, dst, n);
    }
    if (!result) { xflash_counters.bytes_read += (uint32_t)n; }
    return result;
}
int xflash_read(uint32_t a, void *dst, size_t n)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = xflash_read_locked(a, dst, n);
    (void)xSemaphoreGive(xflash_lock); return result;
}
static int xflash_any_locked(uint32_t a, void *dst, size_t n)
{
    int result = xflash_check(a, n);
    if (!dst && n) { return -6; }
    while (!result && n) {
        size_t count = n > sizeof(xflash_bounce) ? sizeof(xflash_bounce) : n;
        result = xflash_read_locked(a, xflash_bounce, count);
        if (result) { break; }
        uint32_t begin = xflash_us();
        memcpy(dst, xflash_bounce, count);
        xflash_counters.bounce_us += xflash_us() - begin;
        xflash_counters.bounce_bytes += (uint32_t)count;
        a += (uint32_t)count; dst = (uint8_t *)dst + count; n -= count;
    }
    return result;
}
int xflash_read_any(uint32_t a, void *dst, size_t n)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = xflash_any_locked(a, dst, n);
    (void)xSemaphoreGive(xflash_lock); return result;
}
static int xflash_wait(uint32_t timeout_us, int erase)
{
    uint32_t begin = xflash_us();
    for (;;) {
        uint8_t sr;
        int result = xflash_status(0, &sr);
        if (result) { return result; }
        if (!(sr & 1u)) { return 0; }
        if (xflash_us() - begin >= timeout_us) { ++xflash_counters.timeouts; return -4; }
        /* The flash operation mutex stays held, but the SPI0 reset guard is free. */
        if (erase) { vTaskDelay(1); } else { ClockP_usleep(20); }
    }
}
static int xflash_wren(void)
{
    int result = xflash_transaction(0x06, 0, 0, 0, NULL, NULL, 0);
    uint8_t sr = 0;
    if (!result) { result = xflash_status(0, &sr); }
    return result ? result : (sr & 2u) ? 0 : -5;
}
int xflash_program(uint32_t a, const void *src, size_t n)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = xflash_check(a, n);
    if (!src && n) { result = -6; }
    while (!result && n) {
        size_t count = xflash_page_size(a, n);
        memcpy(xflash_page, src, count);
        result = xflash_wait(10000, 0);
        if (!result) { result = xflash_wren(); }
        if (!result) { result = xflash_transaction(0x02, a, 1, 0, xflash_page, NULL, count); }
        if (!result) { result = xflash_wait(10000, 0); }
        if (!result) { xflash_counters.bytes_programmed += (uint32_t)count; }
        a += (uint32_t)count; src = (const uint8_t *)src + count; n -= count;
    }
    (void)xSemaphoreGive(xflash_lock); return result;
}
int xflash_erase(uint32_t a, uint32_t n)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = xflash_check(a, n);
    uint8_t opcode = n == 4096 ? xflash_device.id.erase4 : n == 32768 ? xflash_device.id.erase32 :
        n == 65536 ? xflash_device.id.erase64 : 0;
    if (!result && (!opcode || a % n)) { result = -5; }
    if (!result) { result = xflash_wait(4000000, 1); }
    if (!result) { result = xflash_wren(); }
    if (!result) { result = xflash_transaction(opcode, a, 1, 0, NULL, NULL, 0); }
    if (!result) { result = xflash_wait(n == 4096 ? 750000 : n == 32768 ? 2500000 : 4000000, 1); }
    if (!result) { ++xflash_counters.erases; }
    (void)xSemaphoreGive(xflash_lock); return result;
}
int xflash_set_hz(uint32_t hz)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = !xflash_device.id.present ? -1 : hz < 1000000 || hz > 40000000 ? -7 : xflash_open(hz);
    (void)xSemaphoreGive(xflash_lock); return result;
}
int xflash_info(xflash_info_t *info)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = xflash_device.id.present ? 0 : -1;
    for (unsigned i = 0; !result && i < 3; ++i) { result = xflash_status(i, &xflash_device.sr[i]); }
    *info = xflash_device;
    (void)xSemaphoreGive(xflash_lock); return result;
}
void xflash_stats(xflash_stats_t *out)
{
    if (!xflash_lock) { memset(out, 0, sizeof(*out)); return; }
    /* Only tasks write counters. A short snapshot may preempt a benchmark; never wait on IO. */
    taskENTER_CRITICAL(); *out = xflash_counters; taskEXIT_CRITICAL();
}
int xflash_sfdp(uint32_t a, void *dst, size_t n)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = !xflash_device.id.present ? -1 :
        a >= XFLASH_ADDRESS_LIMIT || n > XFLASH_ADDRESS_LIMIT - a ? -2 :
        xflash_transaction(0x5a, a, 1, 1, NULL, dst, n);
    (void)xSemaphoreGive(xflash_lock); return result;
}
int xflash_benchmark(uint32_t n, uint32_t repeat, xflash_bench_t *out)
{
    if (!xflash_lock) { return -1; }
    (void)xSemaphoreTake(xflash_lock, portMAX_DELAY);
    int result = xflash_check(0, n);
    if (!n || !repeat || repeat > 1024) { result = -7; }
    xflash_stats_t before = xflash_counters;
    memset(out, 0, sizeof(*out));
    for (unsigned path = 0; !result && path < 2; ++path) {
        uint64_t elapsed = 0;
        for (uint32_t r = 0; !result && r < repeat; ++r) {
            uint32_t begin = xflash_us();
            for (uint32_t a = 0; !result && a < n;) {
                size_t count = n - a > sizeof(xflash_bounce) ? sizeof(xflash_bounce) : n - a;
                /* Page zero is boot-only scratch; P1's retained header starts at 0x60001000. */
                result = path ? xflash_any_locked(a, (void *)0x60000000u, count) : xflash_read_locked(a, xflash_bounce, count);
                a += (uint32_t)count;
            }
            elapsed += (uint32_t)(xflash_us() - begin);
        }
        uint32_t rate = elapsed ? (uint32_t)((uint64_t)n * repeat * 1000 / elapsed) : 0;
        if (path) { out->psram_kbs = rate; } else { out->dtcm_kbs = rate; }
    }
    out->jobs = xflash_counters.jobs - before.jobs; out->retries = xflash_counters.retries - before.retries;
    out->failed = xflash_counters.failed - before.failed; out->hz = xflash_device.hz;
    out->bounce_us = xflash_counters.bounce_us - before.bounce_us;
    (void)xSemaphoreGive(xflash_lock); return result;
}
