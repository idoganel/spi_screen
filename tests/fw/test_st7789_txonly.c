#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../platform/cc35xx/st7789.c"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

unsigned char st7789_dtcm_begin[1], st7789_dtcm_end[1], st7789_dmem_begin[1], st7789_dmem_end[1];
static struct { uint32_t address, value; } test_regs[96];
static unsigned test_reg_count, test_constraints, test_ends, test_errors, test_starts;
static unsigned test_race, test_auto_complete, test_remaining, test_installs, test_closes;
static unsigned test_busy_reads, test_idle_reads, test_stuck_abort, test_stuck_init, test_stuck_reset;
static uint32_t test_clear_mask, test_last_clear_mask;
static SPIWFF3DMA_Object test_object;
static const SPIWFF3DMA_HWAttrs test_attrs = {SPI1_BASE, 4, 5, 30, 1, 2, 3, 4, 5, 6, 7, 8, 9};
static SPI_Config test_spi = {&test_object, &test_attrs};
static void (*test_handler)(uintptr_t);

#if CC35_DMA_TRACE
void st7789_dma_trace_init(unsigned tx, unsigned rx, uint32_t base, const volatile int *active)
{
    CHECK(tx == 4 && rx == 5 && base == SPI1_BASE && active == &st7789_async.active);
}
void st7789_dma_trace_get(st7789_dma_trace_t *trace, int clear)
{
    CHECK(!clear);
    *trace = (st7789_dma_trace_t){0};
    trace->ring.have_foreign = 1;
    trace->ring.last_foreign_us = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) - 123;
}
#endif

uint32_t *test_register(uint32_t address)
{
    for (unsigned i = 0; i < test_reg_count; ++i) {
        if (test_regs[i].address != address) { continue; }
        if (address == SPI1_BASE + SPI_O_CTL0 && !test_stuck_reset) {
            test_regs[i].value &= ~SPI_CTL0_FIFORST;
        }
        if (address == SPI1_BASE + SPI_O_STA) {
            ++test_idle_reads;
            if (test_busy_reads) {
                --test_busy_reads;
                test_regs[i].value = SPI_STA_BUSY;
                HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) += 1;
            } else { test_regs[i].value = SPI_STA_TFE | SPI_STA_RFE | SPI_STA_TNF; }
        }
        return &test_regs[i].value;
    }
    CHECK(test_reg_count < 96);
    test_regs[test_reg_count].address = address;
    return &test_regs[test_reg_count++].value;
}
uintptr_t HwiP_disable(void) { return 0; }
void HwiP_restore(uintptr_t key) { (void)key; }
void HwiP_clearInterrupt(unsigned interrupt) { CHECK(interrupt == 30); }
void HwiP_setFunc(HwiP_Handle handle, void (*function)(uintptr_t), uintptr_t arg)
{
    CHECK(handle == &test_object.hwi && function == st7789_tx_hwi && !arg);
    ++test_installs;
    test_handler = function;
}
void Power_setConstraint(unsigned constraint) { CHECK(constraint == PowerWFF3_DISALLOW_SLEEP); ++test_constraints; }
void Power_releaseConstraint(unsigned constraint)
{
    CHECK(constraint == PowerWFF3_DISALLOW_SLEEP && test_constraints);
    --test_constraints;
}
void DMAClearInt(uint32_t mask) { test_clear_mask |= mask; test_last_clear_mask = mask; }
void DMAWFF3_clearInterrupt(uint32_t mask) { DMAClearInt(mask); }
void DMAWFF3_connectChannel(uint32_t channel, unsigned event) { CHECK(channel == 4 && event == 9); }
unsigned DMAWFF3_getRemainingBytes(uint32_t channel) { CHECK(channel == 4); return test_remaining; }
static void test_finish(void)
{
    test_remaining = 0;
    HWREG(SPI1_BASE + SPI_O_MIS) = SPI_MIS_DMATX;
    test_handler(0);
}
void DMAWFF3_startTransaction(uint32_t channel, const uint32_t *source, uint32_t *destination,
    uint16_t bytes, bool burst)
{
    CHECK(channel == 4 && source == (const uint32_t *)st7789_tx && bytes && bytes <= 16383 && burst);
    CHECK(destination == (uint32_t *)(SPI1_BASE + SPI_O_TXDATA));
    CHECK(HWREG(SPI1_BASE + SPI_O_DMACR) == SPI_DMACR_TXEN);
    CHECK(HWREG(SPI1_BASE + SPI_O_IMASK) == SPI_IMASK_DMATX);
    CHECK(test_constraints == 1 && st7789_async.constraint_held);
    /* SDK lists deliberately contain garbage. Neither submit nor ISR may
     * follow or overwrite them, including on cancel. */
    CHECK(test_object.headPtr == (SPI_Transaction *)1);
    ++test_starts;
    test_remaining = bytes;
    if (test_auto_complete) { test_finish(); }
    if (test_stuck_abort) {
        HWREG(HOST_DMA_TGT_BASE + HOST_DMA_O_CH0STA + 4 * DMA_CH_OFFSET) = HOST_DMA_CH0STA_RUN_M;
    }
    if (test_stuck_init) {
        HWREG(HOST_DMA_TGT_BASE + HOST_DMA_O_CH0TSTA + 4 * DMA_CH_OFFSET) = HOST_DMA_CH0TSTA_STA_M;
    }
}
void GPIO_write(unsigned pin, unsigned value)
{
    (void)value;
    if (pin == CONFIG_LCD_DC) { CHECK(!test_busy_reads && !st7789_async.constraint_held); }
}
void GPIO_setConfigAndMux(unsigned pin, unsigned config, unsigned mux) { (void)pin; (void)config; (void)mux; }
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *buffer) { *buffer = 0; return buffer; }
int xSemaphoreGive(SemaphoreHandle_t semaphore) { CHECK(!*semaphore); *semaphore = 1; return 1; }
void xSemaphoreGiveFromISR(SemaphoreHandle_t semaphore, BaseType_t *wake)
{
    *wake = pdTRUE;
    (void)xSemaphoreGive(semaphore);
}
int xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks)
{
    CHECK(ticks < 10000);
    if (ticks && !*semaphore) { HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) += ticks * 1000; }
    if (!ticks && test_race) { test_race = 0; test_finish(); }
    if (!*semaphore) { return pdFALSE; }
    *semaphore = 0;
    return pdTRUE;
}
bool SPI_transfer(SPI_Handle handle, SPI_Transaction *transaction)
{
    (void)handle; (void)transaction;
    CHECK(0);
    return false;
}
void SPI_init(void) { }
void SPI_close(SPI_Handle handle)
{
    CHECK(handle == &test_spi && !test_busy_reads);
    ++test_closes;
    test_handler = NULL;
}
SPI_Handle SPI_open(unsigned index, const SPI_Params *params)
{
    CHECK(index == CONFIG_SPI_LCD && params->transferCallbackFxn == st7789_sdk_unused);
    HWREG(SPI1_BASE + SPI_O_CTL1) = 0;
    return &test_spi;
}
void SPI_Params_init(SPI_Params *params) { memset(params, 0, sizeof(*params)); }
void ClockP_getCpuFreq(ClockP_FreqHz *frequency) { frequency->lo = 160000000; }
void wifi_hif_snapshot(wifi_hif_stats_t *stats) { stats->hif_reads = 73; }
uint32_t prof_systick_cycles(void) { return 0; }
uint32_t prof_cycles_to_us(uint32_t cycles) { return cycles / 160; }
void sys_stats_spi_begin(uint32_t bytes) { CHECK(bytes); }
void sys_stats_spi_end(int success) { (void)success; ++test_ends; }
void sys_stats_spi_error(void) { ++test_errors; }
void sys_timeline_event(unsigned type, uint32_t value)
{
    CHECK(type == SYS_TIMELINE_LCD && value == st7789_recovery.timeouts);
}
void cc35_delay_ms(uint32_t ms) { (void)ms; }

static void test_setup(void)
{
    memset(test_regs, 0, sizeof(test_regs)); test_reg_count = 0;
    memset(&test_object, 0, sizeof(test_object)); memset(&st7789_async, 0, sizeof(st7789_async));
    test_object.headPtr = test_object.tailPtr = test_object.completedTransfers = (SPI_Transaction *)1;
    st7789_recovery = (st7789_recovery_t){0};
    st7789_snapshot = st7789_first_snapshot = (st7789_snapshot_t){0};
    st7789_callback_status = (st7789_dma_status_t){0}; st7789_priority = (st7789_dma_priority_t){0};
    st7789_quiesce_failed = 0;
    test_constraints = test_ends = test_errors = test_starts = test_busy_reads = test_idle_reads = 0;
    test_race = test_auto_complete = test_remaining = test_installs = test_closes = 0;
    test_stuck_abort = test_stuck_init = test_stuck_reset = test_clear_mask = 0;
    st7789_ready = 1; st7789_spi = &test_spi; st7789_clock = 40000000;
    st7789_config = st7789_panel_240x240;
    st7789_async.bits = 8; st7789_async.done = xSemaphoreCreateBinaryStatic(&st7789_async.semaphore);
    st7789_stream = (st7789_stream_t){0, 0, 240, 240, 0, 1};
    st7789_remaining = 0;
    test_handler = st7789_tx_hwi;
    HWREG(SPI1_BASE + SPI_O_STA) = SPI_STA_TFE | SPI_STA_RFE | SPI_STA_TNF;
    HWREG(SPI1_BASE + SPI_O_CTL1) = SPI_CTL1_EN;
    HWREG(HOST_DMA_TGT_BASE + 0x18) = 0x1f0f0f00;
}

int main(void)
{
    char text[384];
    test_setup();
    CHECK(st7789_start(st7789_tx, 16383) == 0 && test_starts == 1 && test_constraints == 1);
    HWREG(SPI1_BASE + SPI_O_MIS) = SPI_MIS_DMATX;
    test_handler(0); /* A premature DMATX must not signal completion. */
    CHECK(!*st7789_async.done && st7789_callback_status.unexpected == 1 && test_constraints == 1);
    HWREG(SPI1_BASE + SPI_O_MIS) = SPI_ICLR_DMARX;
    test_handler(0);
    CHECK(!*st7789_async.done && st7789_callback_status.unexpected_bits == 0x180);
    test_finish();
    CHECK(test_constraints == 0 && st7789_async.active && *st7789_async.done && test_ends == 1);
    test_handler(0); /* Duplicate completion never posts/relinquishes twice. */
    CHECK(st7789_callback_status.tx_completed == 1 && st7789_callback_status.unexpected == 3);
    CHECK(st7789_wait() == 0 && st7789_callback_status.jobs == 1 && !st7789_async.active);
    CHECK(!st7789_callback_status.completed && !st7789_callback_status.failed);
    CHECK(test_clear_mask == (1u << 4) && !HWREG(SPI1_BASE + SPI_O_DMACR));

    /* DMATX frees the source, but neither wait nor the next same-width job
     * waits for a draining FIFO or changes CTL0/CTL1. */
    test_setup(); test_auto_complete = 1;
    test_busy_reads = 20;
    uint32_t ctl0 = HWREG(SPI1_BASE + SPI_O_CTL0), ctl1 = HWREG(SPI1_BASE + SPI_O_CTL1);
    CHECK(st7789_start(st7789_tx, 100) == 0 && st7789_wait() == 0);
    CHECK(st7789_start(st7789_tx, 100) == 0 && st7789_wait() == 0);
    CHECK(test_busy_reads == 20 && !test_idle_reads && !test_closes);
    CHECK(HWREG(SPI1_BASE + SPI_O_CTL0) == ctl0 && HWREG(SPI1_BASE + SPI_O_CTL1) == ctl1);
    static uint16_t pixels[9000];
    st7789_remaining = 9000;
    CHECK(st7789_write_async(pixels, 9000, ST7789_ORDER_WIRE) == 0 && st7789_wait() == 0);
    CHECK(test_starts == 4 && test_busy_reads == 20 && !test_idle_reads);
    CHECK(st7789_stream.pixels == 9100 && !st7789_remaining && !st7789_async.left);
    CHECK(st7789_command(0x2c, NULL, 0) == 0 && !test_busy_reads);
    CHECK(st7789_callback_status.idle_wait_max_us == 20);
    CHECK(HWREG(SPI1_BASE + SPI_O_ICLR) & SPI_ICLR_RXOVF);
    test_busy_reads = 7;
    CHECK(st7789_select_bits(16) == 0 && test_installs == 1 && test_closes == 1);
    CHECK(test_handler == st7789_tx_hwi && !test_constraints);
    CHECK(st7789_callback_status.idle_wait_max_us == 20);
    test_busy_reads = 3;
    CHECK(st7789_set_spi_hz(20000000) == 0 && test_installs == 2 && test_closes == 2);
    test_busy_reads = 4;
    CHECK(st7789_init(&st7789_panel_240x240) == 0 && test_installs == 3 && test_closes == 3);
    /* M1d default: LCD priority is written once, at the first open. */
    CHECK(st7789_priority.boot == 0x1f0f0f00 && st7789_priority.current != 0x1f0f0f00 &&
          st7789_priority.current == st7789_dma_priority_value(0x1f0f0f00,
              st7789_priority.tx, st7789_priority.rx, 1));

    test_setup(); CHECK(st7789_start(st7789_tx, 16320) == 0);
    test_busy_reads = 6;
    CHECK(st7789_wait() == -1 && st7789_recovery.timeouts == 1 && st7789_recovery.recovered == 1);
    CHECK(!st7789_recovery.latched && st7789_ready && !test_constraints && test_ends == 1);
    CHECK(!st7789_stream.valid && !st7789_remaining && !st7789_async.active);
    CHECK(st7789_callback_status.cancels == 1 && st7789_callback_status.idle_wait_max_us == 5);
    CHECK(st7789_snapshot.regs[0] == SPI_IMASK_DMATX && st7789_snapshot.regs[3] == SPI_DMACR_TXEN);
    CHECK(st7789_snapshot.tx_channel == 4 && st7789_snapshot.rx_channel == 5 && st7789_snapshot.hif.hif_reads == 73);
#if CC35_DMA_TRACE
    CHECK(st7789_snapshot.foreign_age_us == 123);
#endif
    CHECK(HWREG(HOST_DMA_TGT_BASE + HOST_DMA_O_CH0TCTL2 + 4 * DMA_CH_OFFSET) == DMA_CMD_INIT);
    CHECK(!HWREG(HOST_DMA_TGT_BASE + HOST_DMA_O_CH0TCTL2 + 5 * DMA_CH_OFFSET));
    CHECK(test_last_clear_mask == (1u << 4) && !HWREG(SPI1_BASE + SPI_O_IMASK));
    CHECK(test_object.headPtr == (SPI_Transaction *)1 && test_object.completedTransfers == (SPI_Transaction *)1);
    CHECK(st7789_snapshot_format(text, sizeof(text), 23, &st7789_recovery, &st7789_snapshot));
    CHECK(strstr(text, "CH5 STA") && strstr(text, "role=rx-unused"));
    CHECK(st7789_start(st7789_tx, 100) == 0 && st7789_wait() == -1 && st7789_timeout_latched());
    st7789_timeout_rearm(); CHECK(!st7789_timeout_latched());

    test_setup(); CHECK(st7789_start(st7789_tx, 100) == 0);
    test_race = 1;
    CHECK(st7789_wait() == 0 && !st7789_recovery.timeouts && !test_constraints);
    test_setup(); CHECK(st7789_start(st7789_tx, 100) == 0 && st7789_wait() == -1);
    test_auto_complete = 1;
    CHECK(st7789_start(st7789_tx, 100) == 0 && st7789_wait() == 0 && !st7789_recovery.consecutive);
    test_auto_complete = 0;
    CHECK(st7789_start(st7789_tx, 100) == 0 && st7789_wait() == -1 && !st7789_timeout_latched());
    for (unsigned fault = 0; fault < 4; ++fault) {
        test_setup();
        test_stuck_abort = fault == 0; test_stuck_init = fault == 1; test_stuck_reset = fault == 2;
        CHECK(st7789_start(st7789_tx, 100) == 0);
        if (fault == 3) { test_busy_reads = ST7789_POLL_LIMIT + 2; }
        CHECK(st7789_wait() == -1 && st7789_timeout_latched() && !test_constraints);
        st7789_timeout_rearm(); CHECK(st7789_timeout_latched());
    }
    test_setup();
    CHECK(st7789_start(st7789_tx, 16384) == -1 && !test_starts && !test_constraints);
    st7789_async.bits = 16;
    CHECK(st7789_start(st7789_tx, 2) == -1 && !test_starts); /* Fake bounds are not DMEM. */
    puts("TX-only HWI, overlap, wire fences, reopen, timeout/race, single-channel cancel and latch passed");
    return 0;
}
