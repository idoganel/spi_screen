#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../platform/cc35xx/st7789.c"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

unsigned char st7789_dtcm_begin[1], st7789_dtcm_end[1], st7789_dmem_begin[1], st7789_dmem_end[1];
static struct { uint32_t address, value; } test_regs[96];
static unsigned test_reg_count, test_constraints, test_errors, test_end_calls;
static unsigned test_timeout_events;
static unsigned test_reads, test_resets, test_complete, test_race, test_abort_stuck, test_reset_stuck;
static uint32_t test_clear_mask;
static SPIWFF3DMA_Object test_object;
/* Deliberately use channels other than 0/1 to prove we use HWAttrs. */
static const SPIWFF3DMA_HWAttrs test_attrs = {SPI1_BASE, 4, 5, 30, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static SPI_Config test_spi = {&test_object, &test_attrs};
#if CC35_DMA_TRACE
void st7789_dma_trace_init(unsigned tx, unsigned rx, uint32_t base, const volatile int *active)
{
    CHECK(tx == 4 && rx == 5 && base == SPI1_BASE && active == &st7789_async.active);
}
void st7789_dma_trace_get(st7789_dma_trace_t *trace, int clear)
{
    CHECK(!clear);
    *trace = (st7789_dma_trace_t){0};
    trace->enabled = trace->ring.foreign = trace->ring.have_foreign = 1;
    trace->ring.last_foreign_us = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) - 123;
}
#endif

uint32_t *test_register(uint32_t address)
{
    ++test_reads;
    for (unsigned i = 0; i < test_reg_count; ++i) {
        if (test_regs[i].address == address) {
            if (address == SPI1_BASE + SPI_O_CTL0 && (test_regs[i].value & SPI_CTL0_FIFORST)) {
                ++test_resets;
                if (!test_reset_stuck) { test_regs[i].value &= ~SPI_CTL0_FIFORST; }
            }
            return &test_regs[i].value;
        }
    }
    CHECK(test_reg_count < 96);
    test_regs[test_reg_count].address = address;
    return &test_regs[test_reg_count++].value;
}
uintptr_t HwiP_disable(void) { return 0; }
void HwiP_restore(uintptr_t key) { (void)key; }
int HwiP_inISR(void) { return 0; }
void HwiP_clearInterrupt(unsigned interrupt) { CHECK(interrupt == 30); }
void Power_setConstraint(unsigned constraint) { (void)constraint; ++test_constraints; }
void Power_releaseConstraint(unsigned constraint) { (void)constraint; CHECK(test_constraints); --test_constraints; }
void DMAClearInt(uint32_t mask) { test_clear_mask = mask; }
void GPIO_write(unsigned pin, unsigned value) { (void)pin; (void)value; }
void GPIO_setConfigAndMux(unsigned pin, unsigned config, unsigned mux) { (void)pin; (void)config; (void)mux; }
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *buffer) { *buffer = 0; return buffer; }
int xSemaphoreGive(SemaphoreHandle_t semaphore) { *semaphore = 1; return 1; }
void xSemaphoreGiveFromISR(SemaphoreHandle_t semaphore, BaseType_t *wake) { *wake = 0; (void)xSemaphoreGive(semaphore); }
static void test_finish(void)
{
    test_object.headPtr = test_object.tailPtr = test_object.completedTransfers = NULL;
    st7789_async.transaction.status = SPI_TRANSFER_COMPLETED;
    HWREG(SPI1_BASE + SPI_O_DMACR) = 0;
    Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
    st7789_callback(&test_spi, &st7789_async.transaction);
}
int xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks)
{
    CHECK(ticks < 10000);
    if (ticks && !*semaphore) { HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) += ticks * 1000; }
    if (!ticks && test_race) { test_race = 0; test_finish(); }
    if (*semaphore) { *semaphore = 0; return pdTRUE; }
    return pdFALSE;
}
bool SPI_transfer(SPI_Handle handle, SPI_Transaction *transaction)
{
    CHECK(handle == &test_spi);
    test_object.headPtr = test_object.tailPtr = transaction;
    test_object.framesQueued = transaction->count; test_object.transferSize = transaction->count;
    transaction->nextPtr = NULL;
    HWREG(SPI1_BASE + SPI_O_DMACR) = 0x101;
    Power_setConstraint(PowerWFF3_DISALLOW_SLEEP);
    if (test_complete) { test_finish(); }
    if (test_abort_stuck) { HWREG(HOST_DMA_TGT_BASE + HOST_DMA_O_CH0STA + 4 * DMA_CH_OFFSET) = HOST_DMA_CH0STA_RUN_M; }
    return true;
}
void SPI_init(void) { }
void SPI_close(SPI_Handle handle) { (void)handle; }
SPI_Handle SPI_open(unsigned index, const SPI_Params *params) { (void)index; (void)params; return &test_spi; }
void SPI_Params_init(SPI_Params *params) { memset(params, 0, sizeof(*params)); }
void ClockP_getCpuFreq(ClockP_FreqHz *frequency) { frequency->lo = 160000000; }
void wifi_hif_snapshot(wifi_hif_stats_t *stats) { stats->hif_reads = 73; stats->hif_active = 1; }
uint32_t prof_systick_cycles(void) { return 0; }
uint32_t prof_cycles_to_us(uint32_t cycles) { return cycles / 160; }
void sys_stats_spi_begin(uint32_t bytes) { CHECK(bytes); }
void sys_stats_spi_end(int success) { (void)success; ++test_end_calls; }
void sys_stats_spi_error(void) { ++test_errors; }
void sys_timeline_event(unsigned type, uint32_t value)
{
    CHECK(type == SYS_TIMELINE_LCD && value == ++test_timeout_events);
}
void cc35_delay_ms(uint32_t ms) { (void)ms; }

static void test_setup(void)
{
    memset(test_regs, 0, sizeof(test_regs)); test_reg_count = 0;
    memset(&test_object, 0, sizeof(test_object)); memset(&st7789_async, 0, sizeof(st7789_async));
    st7789_recovery = (st7789_recovery_t){0}; st7789_snapshot = (st7789_snapshot_t){0};
    st7789_first_snapshot = (st7789_snapshot_t){0};
    st7789_callback_status = (st7789_dma_status_t){0};
    st7789_priority = (st7789_dma_priority_t){0};
    st7789_quiesce_failed = 0; test_abort_stuck = test_reset_stuck = 0;
    test_constraints = test_errors = test_end_calls = test_reads = test_resets = 0;
    test_timeout_events = 0;
    test_complete = test_race = 0; st7789_ready = 1;
    st7789_windows = (st7789_window_stats_t){0};
    st7789_spi = &test_spi; st7789_clock = 40000000; st7789_config = st7789_panel_240x240;
    st7789_async.bits = 8; st7789_async.done = xSemaphoreCreateBinaryStatic(&st7789_async.semaphore);
    st7789_stream = (st7789_stream_t){0, 0, 240, 240, 0, 0};
    HWREG(SPI1_BASE + SPI_O_IMASK) = 0x181;
    HWREG(SPI1_BASE + SPI_O_RIS) = 0x70;
    HWREG(SPI1_BASE + SPI_O_STA) = 0xf;
    HWREG(SPI1_BASE + SPI_O_CTL1) = SPI_CTL1_EN;
}
static void test_job(void)
{
    CHECK(st7789_start(st7789_tx, 16320) == 0);
    st7789_async.left = 2;
}
int main(void)
{
    char text[384], tiny[4];
    CHECK(st7789_timeout_ms(16383, 40000000) == 20);
    CHECK(st7789_timeout_ms(16382, 100000) == 5243);
    CHECK(st7789_timeout_ms(100, 100000) == 32);
    CHECK(st7789_timeout_ms(1, 100000) == 20);
    CHECK(st7789_timeout_ms(16383, 0) == 5243);
    test_setup(); CHECK(st7789_set_window(0, 0, 240, 34) == 0); test_job();
    CHECK(st7789_wait() == -1 && st7789_current_panel());
    CHECK(st7789_recovery.timeouts == 1 && st7789_recovery.recovered == 1 && !st7789_recovery.latched);
    CHECK(test_timeout_events == 1);
    CHECK(!st7789_async.active && !st7789_async.left && !st7789_stream.valid && !st7789_remaining);
    CHECK(st7789_snapshot.regs[0] == 0x181 && st7789_snapshot.regs[1] == 0x70 && st7789_snapshot.regs[3] == 0x101);
    CHECK(st7789_snapshot.tx_channel == 4 && st7789_snapshot.rx_channel == 5 && st7789_snapshot.hif.hif_reads == 73);
    CHECK(st7789_snapshot.width == 240 && st7789_snapshot.height == 34 && st7789_snapshot.elapsed_us == 22000);
    CHECK(st7789_first_snapshot.elapsed_us == 22000);
#if CC35_DMA_TRACE
    CHECK(st7789_snapshot.foreign_age_us == 123 && st7789_snapshot.trace.ring.foreign == 1);
    CHECK(st7789_first_snapshot.foreign_age_us == 123);
#endif
    CHECK(!HWREG(SPI1_BASE + SPI_O_DMACR) && test_clear_mask == ((1u << 4) | (1u << 5)));
    CHECK(HWREG(HOST_DMA_TGT_BASE + 4 * DMA_CH_OFFSET + HOST_DMA_O_CH0TCTL2) == DMA_CMD_INIT);
    CHECK(HWREG(HOST_DMA_TGT_BASE + 5 * DMA_CH_OFFSET + HOST_DMA_O_CH0TCTL2) == DMA_CMD_INIT);
    CHECK(test_constraints == 0 && test_errors == 1 && test_end_calls == 1 && test_resets);
    CHECK(test_object.headPtr == NULL && test_object.completedTransfers == NULL && !*st7789_async.done);
    CHECK(st7789_snapshot_format(text, sizeof(text), 0, &st7789_recovery, &st7789_snapshot));
    CHECK(strstr(text, "count=1 recovered=1 latched=0") && strstr(text, "bytes=16320"));
    CHECK(st7789_snapshot_format(text, sizeof(text), 17, &st7789_recovery, &st7789_snapshot));
    CHECK(strstr(text, "CH4 STA addr=41a05000"));
    CHECK(!st7789_snapshot_format(tiny, sizeof(tiny), 0, &st7789_recovery, &st7789_snapshot));
    CHECK(!st7789_snapshot_format(text, sizeof(text), 45, &st7789_recovery, &st7789_snapshot));
    CHECK(st7789_set_window(0, 34, 240, 34) == 0);
    HWREG(SPI1_BASE + SPI_O_RIS) = 0x71;
    CHECK(st7789_windows.windows_cmd == 2 && st7789_windows.windows_continued == 0);
    test_job(); CHECK(st7789_wait() == -1 && !st7789_current_panel() && st7789_timeout_latched());
    CHECK(st7789_recovery.timeouts == 2 && st7789_recovery.recovered == 1);
    CHECK(st7789_first_snapshot.regs[1] == 0x70 && st7789_snapshot.regs[1] == 0x71);
    CHECK(st7789_init(&st7789_panel_240x240) == -1);
    st7789_timeout_rearm(); CHECK(!st7789_timeout_latched());
    test_setup(); test_job(); CHECK(st7789_wait() == -1);
    test_complete = 1; CHECK(st7789_start(st7789_tx, 100) == 0 && st7789_wait() == 0);
    CHECK(!st7789_recovery.consecutive);
    test_complete = 0; test_job(); CHECK(st7789_wait() == -1 && !st7789_timeout_latched());
    test_setup(); test_job(); test_race = 1; st7789_async.left = 0;
    CHECK(st7789_wait() == 0 && !st7789_recovery.timeouts && !test_constraints);
    CHECK(test_timeout_events == 0);
    test_setup(); test_job(); test_object.headPtr = test_object.tailPtr = NULL;
    test_object.completedTransfers = &st7789_async.transaction;
    CHECK(st7789_wait() == -1 && !test_object.completedTransfers && !test_constraints);
    test_setup(); test_abort_stuck = 1; test_job();
    CHECK(st7789_wait() == -1 && st7789_timeout_latched() && test_reads < 1000);
    st7789_timeout_rearm(); CHECK(st7789_timeout_latched());
    test_setup(); test_reset_stuck = 1; test_job();
    CHECK(st7789_wait() == -1 && st7789_timeout_latched() && test_reads < 1000);
    test_setup(); test_job(); HWREG(SPI1_BASE + SPI_O_STA) |= SPI_STA_BUSY;
    CHECK(st7789_wait() == -1 && st7789_timeout_latched() && !st7789_current_panel());
    test_setup(); test_job();
    HWREG(HOST_DMA_TGT_BASE + 4 * DMA_CH_OFFSET + HOST_DMA_O_CH0TSTA) = HOST_DMA_CH0TSTA_STA_M;
    CHECK(st7789_wait() == -1 && st7789_timeout_latched() && test_reads < 1200);
    test_setup();
    st7789_async.frames = 12;
    int statuses[] = {SPI_TRANSFER_COMPLETED, SPI_TRANSFER_FAILED, SPI_TRANSFER_CANCELED,
        SPI_TRANSFER_CSN_DEASSERT, SPI_TRANSFER_STARTED, 99};
    for (unsigned i = 0; i < sizeof(statuses) / sizeof(statuses[0]); ++i) {
        st7789_async.transaction.status = statuses[i];
        st7789_async.transaction.count = i & 1u ? 11 : 12;
        st7789_callback(&test_spi, &st7789_async.transaction);
    }
    st7789_dma_status_t status;
    st7789_dma_status(&status);
    CHECK(status.completed == 1 && status.failed == 1 && status.canceled == 1 && status.csn_deassert == 1);
    CHECK(status.other == 2 && status.short_count == 3);
    HWREG(HOST_DMA_TGT_BASE + 0x18u) = 0x1f0f0f00;
    CHECK(st7789_open(40000000, 8) == 0);
    st7789_dma_priority_t priority;
    st7789_dma_priority(1, &priority);
    CHECK(priority.tx == 4 && priority.rx == 5 && priority.current == 0x08050401);
    st7789_dma_priority(0, &priority);
    CHECK(priority.current == 0x1f0f0f00 && priority.boot == priority.current);
    puts("LCD timeout, pre-cancel snapshot, late callback, recovery/latch and bounded abort/reset passed");
    return 0;
}
