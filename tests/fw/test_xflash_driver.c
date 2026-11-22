#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../platform/cc35xx/xflash.c"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static unsigned test_guard, test_cs, test_stage, test_present, test_fail, test_failures, test_wel;
static unsigned test_busy, test_stuck, test_delays, test_headers, test_pages, test_max_job, test_closes;
static uint8_t test_opcode, test_external[8192], test_flash[131072];
static uint32_t test_time, test_presc, test_scr, test_address;
static const SPIWFF3DMA_HWAttrs test_attrs = {0x2000, 4, 5};
static SPI_Config test_spi = {&test_attrs};
static char test_output[256];
static uint8_t test_dst[40000];

uint32_t *xflash_fake_register(uint32_t a)
{
    return a == SYSTIM_BASE ? &test_time : a == test_attrs.baseAddr ? &test_presc : &test_scr;
}
/* DMA-able memory is an explicit whitelist. Everything else (the test's "PSRAM" array and every
 * stack local) counts as external. The earlier "address near the stack" test depended on where the
 * OS placed the stack relative to this image and failed whenever ASLR put them within 64 KB. */
static int test_inside(const void *p, size_t n, const void *base, size_t size)
{
    uintptr_t a = (uintptr_t)p, b = (uintptr_t)base;
    return a >= b && a - b <= size && n <= size - (a - b);
}
int xflash_fake_internal(const void *p, size_t n)
{
    return p && (test_inside(p, n, test_dst, sizeof(test_dst)) ||
        test_inside(p, n, xflash_bounce, sizeof(xflash_bounce)) ||
        test_inside(p, n, xflash_page, sizeof(xflash_page)) ||
        test_inside(p, n, xflash_command_bytes, sizeof(xflash_command_bytes)) ||
        test_inside(p, n, xflash_response_bytes, sizeof(xflash_response_bytes)) ||
        test_inside(p, n, xflash_header, sizeof(xflash_header)) ||
        test_inside(p, n, xflash_bfpt, sizeof(xflash_bfpt)));
}
uint32_t spi0_guard_take(void) { CHECK(!test_guard); test_guard = 1; return 7; }
void spi0_guard_give(void) { CHECK(test_guard && !test_cs); test_guard = 0; }
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *s) { *s = 0; return s; }
int xSemaphoreTake(SemaphoreHandle_t s, uint32_t ticks) { (void)ticks; CHECK(!*s); *s = 1; return pdTRUE; }
int xSemaphoreGive(SemaphoreHandle_t s) { CHECK(*s); *s = 0; return pdTRUE; }
void ClockP_usleep(uint32_t us) { test_time += us; }
void ClockP_getCpuFreq(ClockP_FreqHz *f) { f->lo = 160000000; }
uint32_t ClockP_getSystemTickPeriod(void) { return 1000; }
void vTaskDelay(unsigned ticks) { CHECK(!test_guard && !test_cs && ticks == 1); ++test_delays; test_time += 1000; }
void cc35_console_write(const char *text) { snprintf(test_output, sizeof(test_output), "%s", text); }
void GPIO_write(unsigned pin, unsigned value)
{
    CHECK(pin == CONFIG_GPIO_XFLASH_CS);
    if (!value) { CHECK(test_guard && !test_cs); test_cs = 1; test_stage = 0; }
    else { test_cs = 0; }
}
void SPI_Params_init(SPI_Params *p) { memset(p, 0, sizeof(*p)); }
SPI_Handle SPI_open(unsigned index, const SPI_Params *p)
{
    CHECK(test_guard && !test_cs && index == CONFIG_SPI_XFLASH);
    CHECK(p->dataSize == 8 && p->transferMode == SPI_MODE_BLOCKING && p->transferTimeout == 250);
    test_presc = 0; test_scr = 40000000 / p->bitRate - 1;
    return &test_spi;
}
void SPI_close(SPI_Handle h) { CHECK(h == &test_spi && test_guard && !test_cs); ++test_closes; }
bool SPI_transfer(SPI_Handle h, SPI_Transaction *t)
{
    CHECK(h == &test_spi && test_guard && test_cs && t->count && t->count <= XFLASH_JOB_MAX);
    CHECK(!t->txBuf || xflash_fake_internal(t->txBuf, t->count));
    CHECK(!t->rxBuf || xflash_fake_internal(t->rxBuf, t->count));
    if (t->count > test_max_job) { test_max_job = (unsigned)t->count; }
    test_time += 2 + (uint32_t)t->count;
    t->status = SPI_TRANSFER_COMPLETED;
    if (!test_stage++) {
        const uint8_t *p = t->txBuf;
        CHECK(p && !t->rxBuf);
        test_opcode = p[0]; ++test_headers;
        if (test_opcode == 0x0b || test_opcode == 0x02 || test_opcode == 0x20 || test_opcode == 0x52 || test_opcode == 0xd8 || test_opcode == 0x5a) {
            CHECK(t->count == (test_opcode == 0x0b || test_opcode == 0x5a ? 5u : 4u));
            test_address = (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        }
        if (test_opcode == 0x06) { test_wel = 1; }
        if (test_opcode == 0x20 || test_opcode == 0x52 || test_opcode == 0xd8) {
            CHECK(test_wel); test_wel = 0; test_busy = 3;
        }
        return true;
    }
    if (test_opcode == 0x0b && test_fail) {
        --test_fail; ++test_failures; t->status = SPI_TRANSFER_CANCELED; return false;
    }
    if (test_opcode == 0x9f) {
        CHECK(t->count == 3);
        const uint8_t id[3] = {0xef, 0x60, 0x18};
        if (test_present) { memcpy(t->rxBuf, id, 3); } else { memset(t->rxBuf, 255, 3); }
    } else if (test_opcode == 0x5a) { memset(t->rxBuf, 255, t->count); }
    else if (test_opcode == 0x05 || test_opcode == 0x35 || test_opcode == 0x15) {
        CHECK(t->count == 1);
        *(uint8_t *)t->rxBuf = test_opcode == 0x05 ? (uint8_t)((test_wel ? 2 : 0) | (test_busy || test_stuck ? 1 : 0)) : 0;
        if (test_busy) { --test_busy; }
    } else if (test_opcode == 0x0b) {
        CHECK(test_address + t->count <= sizeof(test_flash));
        memcpy(t->rxBuf, test_flash + test_address, t->count); test_address += (uint32_t)t->count;
    } else if (test_opcode == 0x02) {
        CHECK(test_wel && (test_address & 255u) + t->count <= 256 && test_address + t->count <= sizeof(test_flash));
        memcpy(test_flash + test_address, t->txBuf, t->count); test_wel = 0; test_busy = 2; ++test_pages;
    } else { CHECK(0); }
    return true;
}
int main(void)
{
    xflash_probe();
    CHECK(strstr(test_output, "XF PROBE present=0 jedec=ffffff") && test_time < 10000 && test_closes == 1);
    CHECK(xflash_read(0, test_dst, 1) == -1 && !test_guard);
    /* Independent reboot fixture. */
    xflash_device = (xflash_info_t){0}; xflash_counters = (xflash_stats_t){0};
    test_present = 1; test_time = 0;
    xflash_probe(); CHECK(strstr(test_output, "XF PROBE present=1 jedec=ef6018 bytes=16777216 hz=20000000"));
    CHECK(!xflash_read(1, test_dst, sizeof(test_dst)) && test_max_job == 16383 && !test_guard && !test_cs);
    CHECK(xflash_read(0, test_external, 1) == -6);
    test_fail = 1;
    CHECK(!xflash_read(0, test_dst, 100) && xflash_counters.retries == 1 && xflash_counters.failed == 1);
    test_fail = 2;
    CHECK(xflash_read(0, test_dst, 100) == -3 && xflash_counters.retries == 2 && xflash_counters.failed == 3);
    CHECK(!test_guard && !test_cs);
    xflash_pattern(test_external, 255, 512, 42);
    CHECK(!xflash_program(255, test_external, 512) && test_pages == 3);
    CHECK(!xflash_read_any(255, test_external, 512));
    uint32_t mismatch;
    CHECK(!xflash_verify(test_external, 255, 512, 42, &mismatch));
    CHECK(xflash_counters.bounce_bytes == 512);
    CHECK(!xflash_erase(0, 4096) && test_delays >= 3 && xflash_counters.erases == 1);
    unsigned headers = test_headers;
    CHECK(xflash_erase(1, 4096) && xflash_program(XFLASH_ADDRESS_LIMIT - 1, test_dst, 2) == -2);
    CHECK(test_headers == headers);
    test_stuck = 1;
    CHECK(xflash_program(0, test_dst, 1) == -4 && xflash_counters.timeouts == 1 && !test_guard);
    CHECK(xflash_erase(0, 4096) == -4 && xflash_counters.timeouts == 2 && !test_guard);
    test_stuck = 0;
    CHECK(!xflash_set_hz(1000000) && xflash_device.hz == 1000000);
    CHECK(xflash_set_hz(0) && xflash_set_hz(40000001));
    xflash_info_t info; CHECK(!xflash_info(&info) && info.dma_tx == 4 && info.dma_rx == 5);
    xflash_stats_t stats; xflash_stats(&stats);
    CHECK(stats.guard_waits && stats.guard_max_us == 7 && stats.failed == test_failures);
    puts("xflash driver PASS"); return 0;
}
