#include "st7789.h"
#include "bringup.h"
#include "prof.h"
#include "sys_stats.h"
#include "spi0_guard.h"
#if CC35_VIDEO_XFER == 2
#include <stdio.h>
#endif
#if defined(ST7789_HOST_TEST)
#include "st7789_fake.h"
#else
#include <ti/drivers/GPIO.h>
#include <ti/drivers/SPI.h>
#include <ti/drivers/Power.h>
#include <ti/drivers/power/PowerWFF3.h>
#include <ti/drivers/spi/SPIWFF3DMA.h>
#include <ti/drivers/dma/DMAWFF3.h>
#include <ti/drivers/dpl/ClockP.h>
#include <ti/drivers/dpl/HwiP.h>
#include <FreeRTOS.h>
#include <semphr.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(inc/hw_types.h)
#include DeviceFamily_constructPath(inc/hw_spi.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_host_dma.h)
#include DeviceFamily_constructPath(inc/hw_soc_aaon.h)
#include DeviceFamily_constructPath(inc/hw_systim.h)
#include DeviceFamily_constructPath(driverlib/dma.h)
#include "ti_drivers_config.h"
#if CC35_XFLASH
extern const SPI_Config SPI_config[];
#endif
#if CC35_WIFI
#include "wifi_hif.h"
#endif
#endif

/* SPIWFF3DMA.c MAX_DMA_TRANSFER_AMOUNT = 0x3fff bytes. Keep whole pixels. */
#define ST7789_CHUNK_BYTES 16382u
static uint16_t st7789_tx[16384 / 2]
    __attribute__((section(".internalRAM.bss.lcd"), aligned(32)));
/* Explicit RX storage avoids the SDK's DTCM scratch at both frame widths. */
#if CC35_LCD_DMA_SDK
static uint16_t st7789_rx[16384 / 2]
    __attribute__((section(".internalRAM.bss.lcd"), aligned(32)));
#endif
static SPI_Handle st7789_spi;
static st7789_config_t st7789_config;
static uint32_t st7789_clock;
static size_t st7789_remaining;
static st7789_stream_t st7789_stream;
static st7789_window_stats_t st7789_windows;
static int st7789_ready;
static st7789_recovery_t st7789_recovery;
static st7789_snapshot_t st7789_snapshot;
static st7789_snapshot_t st7789_first_snapshot;
static st7789_dma_status_t st7789_callback_status;
static st7789_dma_priority_t st7789_priority;
static int st7789_quiesce_failed;
static uint16_t st7789_job_x, st7789_job_y, st7789_job_w, st7789_job_h;

/* The transaction must outlive SPI_transfer(), including an immediate callback. */
static struct {
#if CC35_LCD_DMA_SDK
    SPI_Transaction transaction;
#else
    volatile int constraint_held, completed;
#endif
    StaticSemaphore_t semaphore;
    SemaphoreHandle_t done;
    const uint8_t *next;
    st7789_order_t order;
    size_t left, frames;
    uint32_t switch_cycles;
    unsigned bits;
    uint32_t start_us, timeout_ms;
    TickType_t wait_ticks;
    int staged;
    int active;
} st7789_async __attribute__((section(".internalRAM.bss.lcd"), aligned(4)));

/* Controller RAM is 240x320: MY needs Y=80; MV+MY needs X=80.
 * Keep offsets explicit because modules differ. See docs/PLAN.md. */
const st7789_config_t st7789_panel_240x240 = {240, 240, 0, 0, 0x00, 1, 40000000};

const st7789_config_t *st7789_current_panel(void)
{
    return st7789_ready ? &st7789_config : NULL;
}

static int st7789_open(uint32_t hz, unsigned bits);
static void st7789_continuous_cs(void);
static int st7789_fifo_idle(uint32_t base);

void st7789_timeouts(st7789_recovery_t *state, st7789_snapshot_t *snapshot)
{
    uintptr_t key = HwiP_disable();
    *state = st7789_recovery;
#if CC35_HSM_I2S_TEST
    if (snapshot) { *snapshot = st7789_snapshot; }
#else
    *snapshot = st7789_snapshot;
#endif
    HwiP_restore(key);
}

void st7789_timeouts_first(st7789_recovery_t *state, st7789_snapshot_t *snapshot)
{
    uintptr_t key = HwiP_disable();
    *state = st7789_recovery;
    *snapshot = st7789_first_snapshot;
    HwiP_restore(key);
}

void st7789_dma_status(st7789_dma_status_t *status)
{
    uintptr_t key = HwiP_disable();
    *status = st7789_callback_status;
    HwiP_restore(key);
}

void st7789_dma_priority(int mode, st7789_dma_priority_t *priority)
{
    uintptr_t key = HwiP_disable();
    if (st7789_priority.ready) {
        if (mode == 0 || mode == 1) {
            HWREG(HOST_DMA_TGT_BASE + 0x18u) = st7789_dma_priority_value(
                st7789_priority.boot, st7789_priority.tx, st7789_priority.second, mode);
        }
        st7789_priority.current = HWREG(HOST_DMA_TGT_BASE + 0x18u);
    }
    *priority = st7789_priority;
    HwiP_restore(key);
}

int st7789_timeout_latched(void) { return (int)st7789_recovery.latched; }
void st7789_timeout_rearm(void)
{
    if (!st7789_quiesce_failed && !st7789_async.active) {
        st7789_recovery.latched = st7789_recovery.consecutive = 0;
    }
}

static uint32_t st7789_read_register(uint32_t address, void *context)
{
    (void)context;
    return HWREG(address);
}

/* SDK cancel spins on DMA RUN/BUSY and resets SPI0 even for SPI1.
 * Bound every poll and reset only our IP. TX-only never owns an SDK list.
 * Caller masks IRQs, rechecks the semaphore and snapshots before entering. */
#if CC35_DMA_TRACE
__attribute__((noinline, section(".st7789_cancel_trace")))
#endif
static int st7789_cancel(void)
{
    const SPIWFF3DMA_HWAttrs *attrs = st7789_spi->hwAttrs;
#if CC35_LCD_DMA_SDK
    SPIWFF3DMA_Object *object = st7789_spi->object;
#endif
    uint32_t base = attrs->baseAddr;
    uint32_t ctl1 = HWREG(base + SPI_O_CTL1);
    unsigned channels[] = {attrs->txDmaChannel
#if CC35_LCD_DMA_SDK
        , attrs->rxDmaChannel
#endif
    };
    int ok = 1;
    HWREG(base + SPI_O_IMASK) = 0;
    HWREG(base + SPI_O_DMACR) &= ~(SPI_DMACR_TXEN | SPI_DMACR_RXEN);
    for (unsigned i = 0; i < sizeof(channels) / sizeof(channels[0]); ++i) {
        uint32_t channel_base = HOST_DMA_TGT_BASE + channels[i] * DMA_CH_OFFSET;
        uint32_t job_control = HWREG(channel_base + HOST_DMA_O_CH0JCTL);
        unsigned budget = 256;
        HWREG(channel_base + HOST_DMA_O_CH0TCTL2) = DMA_CMD_ABORT;
        /* SDK documents ABORT <=8 DMA clocks; leave ample bus margin. */
        while (HWREG(channel_base + HOST_DMA_O_CH0STA) & HOST_DMA_CH0STA_RUN_M) {
            if (!--budget) { ok = 0; break; }
        }
        if (budget) {
            /* TRM CHnTSTA.STA persists after a bus exception until INIT;
             * clearing the interrupt alone cannot make that channel reusable. */
            HWREG(channel_base + HOST_DMA_O_CH0TCTL2) = DMA_CMD_INIT;
            budget = 256;
            while ((HWREG(channel_base + HOST_DMA_O_CH0STA) &
                    (HOST_DMA_CH0STA_RUN_M | DMA_HW_EVT_EXC)) ||
                   (HWREG(channel_base + HOST_DMA_O_CH0TSTA) & HOST_DMA_CH0TSTA_STA_M)) {
                if (!--budget) { ok = 0; break; }
            }
            HWREG(channel_base + HOST_DMA_O_CH0JCTL) = job_control;
        }
    }
#if !CC35_LCD_DMA_SDK
    ++st7789_callback_status.cancels;
    /* ABORT stops new FIFO writes; let already queued words leave before
     * disabling/resetting the wire. A stuck wire still forces a latch. */
    if (st7789_fifo_idle(base) != 0) { ok = 0; }
#endif
    HWREG(base + SPI_O_CTL1) = ctl1 & ~SPI_CTL1_EN_M;
    HWREG(base + SPI_O_CTL0) |= SPI_CTL0_FIFORST_RST_TRIG;
    unsigned budget = 256;
    while (HWREG(base + SPI_O_CTL0) & SPI_CTL0_FIFORST) {
        if (!--budget) { ok = 0; break; }
    }
    HWREG(base + SPI_O_ICLR) = SPI_ICLR_RXOVF | SPI_ICLR_PER | SPI_ICLR_RTOUT |
        SPI_ICLR_RX | SPI_ICLR_TX | SPI_ICLR_TXEMPTY | SPI_ICLR_IDLE |
        SPI_ICLR_DMARX | SPI_ICLR_DMATX;
    uint32_t channel_mask = 0;
    for (unsigned i = 0; i < sizeof(channels) / sizeof(channels[0]); ++i) { channel_mask |= 1u << channels[i]; }
    DMAClearInt(channel_mask);
    HwiP_clearInterrupt(attrs->intNum);
#if CC35_LCD_DMA_SDK
    /* A late HWI may already have moved our job to the SWI list. Detach it
     * under this same mask so it cannot post a stale semaphore on the next job. */
    if ((object->headPtr == &st7789_async.transaction && !object->completedTransfers) ||
        (!object->headPtr && object->completedTransfers == &st7789_async.transaction)) {
        object->headPtr = object->tailPtr = object->completedTransfers = NULL;
        object->framesQueued = object->framesTransferred = object->transferSize = 0;
        st7789_async.transaction.nextPtr = NULL;
        st7789_async.transaction.status = SPI_TRANSFER_CANCELED;
        st7789_async.transaction.count = 0;
        Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
    } else { ok = 0; }
#else
    if (st7789_async.constraint_held) {
        st7789_async.constraint_held = 0;
        Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
    }
    st7789_async.completed = 0;
#endif
    if (HWREG(base + SPI_O_DMACR) & (SPI_DMACR_TXEN | SPI_DMACR_RXEN)) { ok = 0; }
    if (ok) {
        /* F4 keeps controller pads muxed: enable before any new commands. */
        HWREG(base + SPI_O_CTL1) = ctl1 | SPI_CTL1_EN;
        st7789_continuous_cs();
        uint32_t status = HWREG(base + SPI_O_STA);
        if ((status & (SPI_STA_RFE | SPI_STA_TFE | SPI_STA_BUSY)) != (SPI_STA_RFE | SPI_STA_TFE)) {
            HWREG(base + SPI_O_CTL1) &= ~SPI_CTL1_EN_M;
            ok = 0;
        }
    }
    return ok;
}

static void st7789_continuous_cs(void)
{
    const SPIWFF3DMA_HWAttrs *attrs = st7789_spi->hwAttrs;
    uint32_t ctl1 = HWREG(attrs->baseAddr + SPI_O_CTL1);
    /* SDK default word-by-word CS adds gaps; retain the proven continuous CS. */
    HWREG(attrs->baseAddr + SPI_O_CTL1) = ctl1 & ~SPI_CTL1_EN_M;
    HWREG(attrs->baseAddr + SPI_O_CTL0) |= SPI_CTL0_HWCSN_ENABLE;
    HWREG(attrs->baseAddr + SPI_O_CTL1) = ctl1;
}

static int st7789_select_bits(unsigned bits)
{
    uint32_t start;
    int status;
    if (st7789_spi != NULL && st7789_async.bits == bits) { return 0; }
    /* Caller has drained the previous transaction. Measure close/open only;
     * frame timing also includes this cost, without logging in the hot path. */
    start = prof_systick_cycles();
    status = st7789_open(st7789_config.spi_hz, bits);
    st7789_async.switch_cycles += prof_systick_cycles() - start;
    return status;
}

uint32_t st7789_switch_us(void) { return prof_cycles_to_us(st7789_async.switch_cycles); }
st7789_window_stats_t st7789_window_stats(void) { return st7789_windows; }
void st7789_window_stats_reset(void) { st7789_windows = (st7789_window_stats_t){0}; }

extern unsigned char st7789_dtcm_begin[], st7789_dtcm_end[];
extern unsigned char st7789_dmem_begin[], st7789_dmem_end[];

static st7789_memory_t st7789_memory(const void *buffer, size_t bytes)
{
    /* Linker bounds follow the SDK ET/PSRAM mode: 64 KiB DTCM with the
     * template's conservative 0xffff length, and DRAM without boot prefix. */
    return st7789_classify((uintptr_t)buffer, bytes,
        (uintptr_t)st7789_dtcm_begin, (uintptr_t)st7789_dtcm_end,
        (uintptr_t)st7789_dmem_begin, (uintptr_t)st7789_dmem_end);
}

#if CC35_LCD_DMA_SDK
static void st7789_callback(SPI_Handle handle, SPI_Transaction *transaction)
{
    (void)handle;
    switch (transaction->status) {
    case SPI_TRANSFER_COMPLETED: ++st7789_callback_status.completed; break;
    case SPI_TRANSFER_FAILED: ++st7789_callback_status.failed; break;
    case SPI_TRANSFER_CANCELED: ++st7789_callback_status.canceled; break;
    case SPI_TRANSFER_CSN_DEASSERT: ++st7789_callback_status.csn_deassert; break;
    default: ++st7789_callback_status.other; break;
    }
    if (transaction->count < st7789_async.frames) { ++st7789_callback_status.short_count; }
    sys_stats_spi_end(transaction->status == SPI_TRANSFER_COMPLETED && transaction->count == st7789_async.frames);
    /* SDK SemaphoreP_post omits an ISR yield. That would add up to a tick
     * per band; request PendSV now, after the driver's SWI callback exits. */
    if (HwiP_inISR()) {
        BaseType_t wake = pdFALSE;
        xSemaphoreGiveFromISR(st7789_async.done, &wake);
        portYIELD_FROM_ISR(wake);
    } else {
        xSemaphoreGive(st7789_async.done);
    }
}
#else
_Static_assert(ST7789_TX_DMA_DONE == SPI_MIS_DMATX, "SPI DMATX layout changed");

static void st7789_sdk_unused(SPI_Handle handle, SPI_Transaction *transaction)
{
    /* Required by SPI_open's callback-mode assert; no SDK jobs are queued. */
    (void)handle;
    (void)transaction;
}

static void st7789_tx_enable(const SPIWFF3DMA_HWAttrs *attrs)
{
    if (!(HWREG(attrs->baseAddr + SPI_O_CTL1) & SPI_CTL1_EN)) {
        /* Match SDK enableSPI after a pixel-width reopen. Never toggle EN
         * between chunks: disabling also resets both FIFO pointers. */
        HWREG(attrs->baseAddr + SPI_O_CTL1) |= SPI_CTL1_EN;
        GPIO_setConfigAndMux(attrs->sclkPin, GPIO_CFG_NO_DIR, attrs->sclkPinMux);
        GPIO_setConfigAndMux(attrs->picoPin, GPIO_CFG_NO_DIR, attrs->picoPinMux);
        GPIO_setConfigAndMux(attrs->pociPin, GPIO_CFG_INPUT, attrs->pociPinMux);
        GPIO_setConfigAndMux(attrs->csnPin, GPIO_CFG_NO_DIR, attrs->csnPinMux);
    }
}

static void st7789_tx_hwi(uintptr_t arg)
{
    (void)arg;
    const SPIWFF3DMA_HWAttrs *attrs = st7789_spi->hwAttrs;
    uint32_t mis = HWREG(attrs->baseAddr + SPI_O_MIS);
    HWREG(attrs->baseAddr + SPI_O_ICLR) = mis;
    if (st7789_tx_step(&st7789_callback_status, mis,
            DMAWFF3_getRemainingBytes(attrs->txDmaChannel), st7789_async.constraint_held)) {
        DMAWFF3_clearInterrupt(1u << attrs->txDmaChannel);
        HWREG(attrs->baseAddr + SPI_O_DMACR) &= ~SPI_DMACR_TXEN;
        st7789_async.constraint_held = 0;
        Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
        /* active remains set until wait consumes this job's semaphore. */
        st7789_async.completed = 1;
        sys_stats_spi_end(1);
        BaseType_t wake = pdFALSE;
        xSemaphoreGiveFromISR(st7789_async.done, &wake);
        portYIELD_FROM_ISR(wake);
    }
}
#endif

static int st7789_error(void)
{
    sys_stats_spi_error();
    st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_ERROR);
    st7789_remaining = 0;
    st7789_ready = 0;
    st7789_async.left = 0;
    return -1;
}

static int st7789_start(const void *buffer, size_t bytes)
{
#if CC35_LCD_DMA_SDK
    SPI_Transaction *transaction = &st7789_async.transaction;
#endif
    if (st7789_spi == NULL || bytes > (st7789_async.bits == 16 ? 16382u : 16383u) ||
        (st7789_async.bits == 16 &&
         (((uintptr_t)buffer & 1u) || (bytes & 1u) ||
          st7789_memory(buffer, bytes) != ST7789_MEMORY_DMEM))) { return st7789_error(); }
#if CC35_LCD_DMA_SDK
    st7789_continuous_cs();
    /* Static storage starts zeroed; SPIWFF3DMA rewrites status/nextPtr. */
    transaction->count = bytes / (st7789_async.bits / 8);
    transaction->txBuf = (void *)buffer;
    transaction->rxBuf = st7789_rx;
    st7789_async.frames = transaction->count;
#else
    st7789_async.frames = bytes / (st7789_async.bits / 8);
#endif
    st7789_async.timeout_ms = st7789_timeout_ms((uint32_t)bytes, st7789_clock);
    /* Round up and cover the partial first RTOS tick; never use FOREVER. */
    st7789_async.wait_ticks = pdMS_TO_TICKS(st7789_async.timeout_ms + portTICK_PERIOD_MS) + 1;
    st7789_async.start_us = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
    st7789_async.active = 1;
    sys_stats_spi_begin((uint32_t)bytes);
#if CC35_LCD_DMA_SDK
    if (!SPI_transfer(st7789_spi, transaction)) {
        sys_stats_spi_end(0);
        st7789_async.active = 0;
        return st7789_error();
    }
#else
    const SPIWFF3DMA_HWAttrs *attrs = st7789_spi->hwAttrs;
    uintptr_t key = HwiP_disable();
    st7789_async.completed = 0;
    Power_setConstraint(PowerWFF3_DISALLOW_SLEEP);
    st7789_async.constraint_held = 1;
    ++st7789_callback_status.jobs;
    DMAWFF3_connectChannel(attrs->txDmaChannel, attrs->txChannelEvtMux);
    DMAWFF3_clearInterrupt(1u << attrs->txDmaChannel);
    HwiP_clearInterrupt(attrs->intNum);
    HWREG(attrs->baseAddr + SPI_O_ICLR) = SPI_ICLR_RXOVF | SPI_ICLR_PER | SPI_ICLR_RTOUT |
        SPI_ICLR_RX | SPI_ICLR_TX | SPI_ICLR_TXEMPTY | SPI_ICLR_IDLE |
        SPI_ICLR_DMARX | SPI_ICLR_DMATX;
    HWREG(attrs->baseAddr + SPI_O_IMASK) = SPI_IMASK_DMATX;
    st7789_tx_enable(attrs);
    HWREG(attrs->baseAddr + SPI_O_DMACR) = SPI_DMACR_TXEN;
    /* initDMA at SPI_open set word size and FIFO destination. Do not toggle
     * EN/HWCSN here: the preceding chunk may still be leaving the FIFO. */
    DMAWFF3_startTransaction(attrs->txDmaChannel, (const uint32_t *)buffer,
        (uint32_t *)(attrs->baseAddr + SPI_O_TXDATA), (uint16_t)bytes, true);
    HwiP_restore(key);
#endif
    return 0;
}

static int st7789_start_chunk(void)
{
    size_t count = st7789_chunk_pixels(st7789_async.left);
    const uint8_t *source = st7789_async.next;
    st7789_memory_t memory = st7789_memory(source, count * 2);
    st7789_dma_plan_t plan = st7789_dma_plan(memory, st7789_async.order);
    st7789_async.staged = plan.stage;
    if (plan.stage) {
        uint8_t *out = (uint8_t *)st7789_tx;
        /* Native DTCM is CPU-swapped into DMEM; only wire-order DTCM is
         * direct. Flash/PSRAM/unaligned sources always CPU-stage. */
        for (size_t i = 0; i < count; ++i) {
            out[2 * i] = source[2 * i + (st7789_async.order == ST7789_ORDER_NATIVE ? 1 : 0)];
            out[2 * i + 1] = source[2 * i + (st7789_async.order == ST7789_ORDER_NATIVE ? 0 : 1)];
        }
        source = out;
    }
    if (st7789_select_bits(plan.bits) != 0) { return -1; }
    st7789_async.next += count * 2;
    st7789_async.left -= count;
    return st7789_start(source, count * 2);
}

int st7789_wait(void)
{
    while (st7789_async.active) {
        if (xSemaphoreTake(st7789_async.done, st7789_async.wait_ticks) != pdTRUE) {
            uintptr_t key = HwiP_disable();
            /* Close the deadline/callback race before inspecting or canceling. */
            if (xSemaphoreTake(st7789_async.done, 0) != pdTRUE) {
                const SPIWFF3DMA_HWAttrs *attrs = st7789_spi->hwAttrs;
                st7789_snapshot = (st7789_snapshot_t){0};
                st7789_snapshot.spi_base = attrs->baseAddr;
                st7789_snapshot.tx_channel = attrs->txDmaChannel;
                st7789_snapshot.rx_channel = attrs->rxDmaChannel;
                st7789_snapshot.bits = st7789_async.bits;
                st7789_snapshot.order = st7789_async.order;
                st7789_snapshot.staged = (uint32_t)st7789_async.staged;
                st7789_snapshot.bytes = (uint32_t)(st7789_async.frames * (st7789_async.bits / 8));
                st7789_snapshot.hz = st7789_clock;
                st7789_snapshot.elapsed_us = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) - st7789_async.start_us;
                st7789_snapshot.timeout_ms = st7789_async.timeout_ms;
                st7789_snapshot.x = st7789_job_x; st7789_snapshot.y = st7789_job_y;
                st7789_snapshot.width = st7789_job_w; st7789_snapshot.height = st7789_job_h;
                st7789_snapshot_capture(&st7789_snapshot, st7789_read_register, NULL);
#if CC35_WIFI
                wifi_hif_snapshot(&st7789_snapshot.hif);
#endif
#if CC35_DMA_TRACE
                st7789_dma_trace_get(&st7789_snapshot.trace, 0);
                if (st7789_snapshot.trace.ring.have_foreign) {
                    st7789_snapshot.foreign_age_us = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) -
                        st7789_snapshot.trace.ring.last_foreign_us;
                }
#endif
                st7789_snapshot_keep_first(&st7789_first_snapshot, &st7789_snapshot, st7789_recovery.timeouts);
                int quiesced = st7789_cancel();
                st7789_quiesce_failed = !quiesced;
                int latch = st7789_recovery_timeout(&st7789_recovery, quiesced);
                st7789_async.active = 0;
                st7789_async.left = st7789_remaining = 0;
                st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_TIMEOUT);
                HwiP_restore(key);
                sys_timeline_event(SYS_TIMELINE_LCD, st7789_recovery.timeouts);
                sys_stats_spi_end(0);
                if (latch) { return st7789_error(); }
                sys_stats_spi_error();
                return -1;
            }
            HwiP_restore(key);
        }
        st7789_async.active = 0;
#if CC35_LCD_DMA_SDK
        if (st7789_async.transaction.status != SPI_TRANSFER_COMPLETED ||
            st7789_async.transaction.count != st7789_async.frames) {
            return st7789_error();
        }
#else
        if (!st7789_async.completed) { return st7789_error(); }
#endif
        st7789_recovery_success(&st7789_recovery);
        /* Count only completed pixels, never merely queued or failed jobs. */
        if (st7789_stream.valid) {
            st7789_stream.pixels += st7789_async.frames * (st7789_async.bits / 8) / 2;
        }
        /* Split and stage only in task context, never in the callback. */
        if (st7789_async.left != 0 && st7789_start_chunk() != 0) { return -1; }
    }
    return 0;
}

static int st7789_transfer(size_t bytes)
{
    return st7789_start(st7789_tx, bytes) == 0 ? st7789_wait() : -1;
}

static int st7789_fifo_idle(uint32_t base)
{
    unsigned budget = ST7789_POLL_LIMIT;
#if !CC35_LCD_DMA_SDK
    uint32_t begin_us = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
#endif
    /* At the minimum 100 kHz, even 32 queued 16-bit FIFO words take only
     * 5.12 ms. 2^20 iterations at 160 MHz allow at least 6.55 ms even at
     * an impossible one cycle/iteration, yet bound stuck BUSY/RX/TX.
     * Interrupts remain enabled; preemption may extend wall time. */
    for (;;) {
        uint32_t status = HWREG(base + SPI_O_STA);
        st7789_poll_t poll = st7789_poll_step(&budget, (status & SPI_STA_RFE) != 0,
            (status & SPI_STA_TFE) != 0, (status & SPI_STA_BUSY) != 0);
        if (poll != ST7789_POLL_AGAIN) {
#if !CC35_LCD_DMA_SDK
            uintptr_t key = HwiP_disable();
            st7789_idle_account(&st7789_callback_status, begin_us, HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U));
            HwiP_restore(key);
#endif
            return poll == ST7789_POLL_DONE ? 0 : st7789_error();
        }
        if (!(status & SPI_STA_RFE)) { (void)HWREG(base + SPI_O_RXDATA); }
    }
}

static void st7789_fifo_bits(uint32_t base, unsigned bits)
{
    uint32_t start = prof_systick_cycles();
    uint32_t ctl1 = HWREG(base + SPI_O_CTL1);
    /* Like SDK configSPI, change DSS only with EN=0. Preserve HWCSN,
     * clocks and the SDK object's dataSize/DMA width; no transaction uses
     * this temporary command width. The idle panel retains RAMWR over CS. */
    HWREG(base + SPI_O_CTL1) = ctl1 & ~SPI_CTL1_EN_M;
    HWREG(base + SPI_O_CTL0) = (HWREG(base + SPI_O_CTL0) & ~SPI_CTL0_DSS_M) | (bits - 1u);
    HWREG(base + SPI_O_CTL1) = ctl1;
    st7789_async.switch_cycles += prof_systick_cycles() - start;
}

static int st7789_fifo_write(uint32_t base, const uint8_t *data, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        unsigned budget = ST7789_POLL_LIMIT;
        for (;;) {
            uint32_t status = HWREG(base + SPI_O_STA);
            st7789_poll_t poll = st7789_poll_step(&budget, 1, (status & SPI_STA_TNF) != 0, 0);
            if (poll == ST7789_POLL_DONE) { break; }
            if (poll == ST7789_POLL_ERROR) { return st7789_error(); }
        }
        HWREG(base + SPI_O_TXDATA) = data[i];
    }
    return st7789_fifo_idle(base);
}

static int st7789_command(uint8_t command, const uint8_t *data, size_t n)
{
    const SPIWFF3DMA_HWAttrs *attrs;
    uint32_t base, mask;
    int status = -1;
    st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_COMMAND);
    if (st7789_wait() != 0 || st7789_spi == NULL || n > 4) { return st7789_error(); }
    attrs = st7789_spi->hwAttrs;
    base = attrs->baseAddr;
    Power_setConstraint(PowerWFF3_DISALLOW_SLEEP);
    mask = HWREG(base + SPI_O_IMASK);
    HWREG(base + SPI_O_IMASK) = 0;
    /* SDK hwiFxn disables both request enables before posting the callback.
     * Its DMA/RXOVF interrupt masks remain set. Mask locally so polled RX
     * cannot enter the driver's headPtr-dependent ISR. Never steal live DMA. */
    if (HWREG(base + SPI_O_DMACR) & (SPI_DMACR_TXEN | SPI_DMACR_RXEN)) {
        (void)st7789_error();
        goto done;
    }
    if (st7789_fifo_idle(base) != 0) { goto done; }
    if (st7789_async.bits != 8) { st7789_fifo_bits(base, 8); }
    if (!(HWREG(base + SPI_O_CTL1) & SPI_CTL1_EN)) {
        /* Match SDK enableSPI: enable first, then mux controller pads.
         * SPI_open leaves them unmuxed until the first SDK transaction. */
        HWREG(base + SPI_O_CTL1) |= SPI_CTL1_EN;
        GPIO_setConfigAndMux(attrs->sclkPin, GPIO_CFG_NO_DIR, attrs->sclkPinMux);
        GPIO_setConfigAndMux(attrs->picoPin, GPIO_CFG_NO_DIR, attrs->picoPinMux);
        GPIO_setConfigAndMux(attrs->pociPin, GPIO_CFG_INPUT, attrs->pociPinMux);
        GPIO_setConfigAndMux(attrs->csnPin, GPIO_CFG_NO_DIR, attrs->csnPinMux);
    }
    /* fifo_write drains RX and waits for TFE AND !BUSY before each DC edge.
     * A phase queues at most four bytes, safely below the 32-entry RX FIFO. */
    GPIO_write(CONFIG_LCD_DC, 0);
    if (st7789_fifo_write(base, &command, 1) != 0) { goto done; }
    GPIO_write(CONFIG_LCD_DC, 1);
    if (st7789_fifo_write(base, data, n) != 0) { goto done; }
    if (st7789_async.bits != 8) { st7789_fifo_bits(base, st7789_async.bits); }
    status = 0;
done:
    /* On a timeout do not change DC/DSS while a word might still shift.
     * Quiesce the IP; the existing not-ready error path requires init. */
    if (status != 0) { HWREG(base + SPI_O_CTL1) &= ~SPI_CTL1_EN_M; }
    HWREG(base + SPI_O_ICLR) = SPI_ICLR_RXOVF | SPI_ICLR_PER | SPI_ICLR_RTOUT |
        SPI_ICLR_RX | SPI_ICLR_TX | SPI_ICLR_TXEMPTY | SPI_ICLR_IDLE |
        SPI_ICLR_DMARX | SPI_ICLR_DMATX;
    HWREG(base + SPI_O_IMASK) = mask;
    Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
    return status;
}

static int st7789_open(uint32_t hz, unsigned bits)
{
    SPI_Params params;
    ClockP_FreqHz cpu;
    const SPIWFF3DMA_HWAttrs *attrs;
    uint32_t prescaler, scr;
    if (st7789_recovery.latched || st7789_quiesce_failed) { return -1; }
    st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_REOPEN);
    if (st7789_async.done == NULL) {
        st7789_async.done = xSemaphoreCreateBinaryStatic(&st7789_async.semaphore);
        if (st7789_async.done == NULL) { return st7789_error(); }
    }
    st7789_clock = 0;
    if (st7789_spi != NULL) {
#if !CC35_LCD_DMA_SDK
        if (st7789_fifo_idle(((const SPIWFF3DMA_HWAttrs *)st7789_spi->hwAttrs)->baseAddr) != 0) { return -1; }
#endif
        (void)spi0_guard_take();
        SPI_close(st7789_spi);
        st7789_spi = NULL;
        spi0_guard_give();
    }
    SPI_init();
    SPI_Params_init(&params);
    params.mode = SPI_CONTROLLER;
    params.transferMode = SPI_MODE_CALLBACK;
#if CC35_LCD_DMA_SDK
    params.transferCallbackFxn = st7789_callback;
#else
    params.transferCallbackFxn = st7789_sdk_unused;
#endif
    params.frameFormat = SPI_POL0_PHA0;
    params.dataSize = bits;
    params.bitRate = hz;
    (void)spi0_guard_take();
    st7789_spi = SPI_open(CONFIG_SPI_LCD, &params);
    spi0_guard_give();
    if (st7789_spi == NULL) {
        st7789_ready = 0;
        return -1;
    }
    attrs = st7789_spi->hwAttrs;
#if !CC35_LCD_DMA_SDK
    /* SDK 10.20.00.39: object->hwi is HwiP_Struct (SPIWFF3DMA.h:899).
     * close destructs it; install again after every successful reopen. */
    SPIWFF3DMA_Object *object = st7789_spi->object;
    HwiP_setFunc((HwiP_Handle)&object->hwi, st7789_tx_hwi, 0);
#endif
    if (!st7789_priority.ready) {
        st7789_priority.boot = st7789_priority.current = HWREG(HOST_DMA_TGT_BASE + 0x18u);
        st7789_priority.tx = attrs->txDmaChannel;
        st7789_priority.rx = attrs->rxDmaChannel;
        unsigned flash_rx = attrs->rxDmaChannel;
#if CC35_XFLASH
        flash_rx = ((const SPIWFF3DMA_HWAttrs *)SPI_config[CONFIG_SPI_XFLASH].hwAttrs)->rxDmaChannel;
#endif
        st7789_priority.second = st7789_dma_priority_second(attrs->rxDmaChannel, flash_rx,
#if CC35_XFLASH
            1,
#else
            0,
#endif
            CC35_LCD_DMA_SDK);
        st7789_priority.ready = 1;
        /* M1d board A/B: with priority off, 1 MB/s UDP drove the RTOS heap
         * low-water mark to 47 KB (134 KB with it on) at no upload-rate cost.
         * The SDK path also needs it to avoid the RX-overflow cancel (#9). */
        HWREG(HOST_DMA_TGT_BASE + 0x18u) = st7789_dma_priority_value(
            st7789_priority.boot, st7789_priority.tx, st7789_priority.second, 1);
        st7789_priority.current = HWREG(HOST_DMA_TGT_BASE + 0x18u);
    }
#if CC35_DMA_TRACE
    st7789_dma_trace_init(attrs->txDmaChannel, attrs->rxDmaChannel, attrs->baseAddr, &st7789_async.active);
#endif
    ClockP_getCpuFreq(&cpu);
    /* Read configured registers, not object->bitRate (the requested rate).
     * SDK initHw uses CPU/2 as the CC35xx SPI functional clock. */
    prescaler = ((HWREG(attrs->baseAddr + SPI_O_CLKCFG0) &
                  SPI_CLKCFG0_PRESC_M) >> SPI_CLKCFG0_PRESC_S) + 1;
    scr = ((HWREG(attrs->baseAddr + SPI_O_CLKCFG1) &
            SPI_CLKCFG1_SCR_M) >> SPI_CLKCFG1_SCR_S) + 1;
    st7789_clock = cpu.lo / 2 / prescaler / (2 * scr);
    st7789_config.spi_hz = hz;
    st7789_async.bits = bits;
    st7789_continuous_cs();
    return 0;
}

int st7789_set_spi_hz(uint32_t hz)
{
    st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_HZ);
    if (hz < 100000 || hz > 40000000) { return -1; }
    if (st7789_wait() != 0) { return -1; }
    st7789_remaining = 0;
    return st7789_open(hz, 8);
}

uint32_t st7789_actual_hz(void)
{
    return st7789_clock;
}

int st7789_init(const st7789_config_t *config)
{
    uint8_t color_mode = 0x55;
    uint32_t ram_w, ram_h;
    st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_INIT);
    if (config == NULL || st7789_recovery.latched) { return -1; }
    ram_w = (config->madctl & 0x20) != 0 ? 320 : 240;
    ram_h = (config->madctl & 0x20) != 0 ? 240 : 320;
    if (config->width == 0 || config->height == 0 ||
        (uint32_t)config->width + config->x_offset > ram_w ||
        (uint32_t)config->height + config->y_offset > ram_h) { return -1; }
    if (st7789_wait() != 0) { return -1; }
    st7789_ready = 0;
    st7789_config = *config;
    if (st7789_set_spi_hz(config->spi_hz) != 0) { return -1; }
    /* Sitronix ST7789V3 v0.1 (2020/08), 7.4.5 and 9.1 commands.
     * Extra tick covers vTaskDelay's partial first tick. No vendor gamma or
     * porch overrides: retain the panel's factory NVM/reset settings. */
    GPIO_write(CONFIG_LCD_RES, 0);
    cc35_delay_ms(2);
    GPIO_write(CONFIG_LCD_RES, 1);
    cc35_delay_ms(121);
    if (st7789_command(0x01, NULL, 0) != 0) { return -1; }
    cc35_delay_ms(121);
    if (st7789_command(0x11, NULL, 0) != 0) { return -1; }
    cc35_delay_ms(121);
    if (st7789_command(0x3a, &color_mode, 1) != 0 ||
        st7789_command(0x36, &config->madctl, 1) != 0 ||
        st7789_command(config->invert ? 0x21 : 0x20, NULL, 0) != 0 ||
        st7789_command(0x13, NULL, 0) != 0 ||
        st7789_command(0x29, NULL, 0) != 0) { return -1; }
    st7789_ready = 1;
    return 0;
}

int st7789_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    uint16_t x0, y0, x1, y1;
    uint8_t columns[4], rows[4];
    st7789_window_plan_t plan;
    if (st7789_wait() != 0) { return -1; }
    st7789_async.switch_cycles = 0;
    if (st7789_remaining != 0) {
        st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_SHORT_WRITE);
    }
    if (!st7789_ready || st7789_window_plan(&st7789_stream, st7789_remaining,
            st7789_config.width, st7789_config.height, x, y, w, h, &plan) != 0) {
        return st7789_error();
    }
    st7789_remaining = (size_t)w * h;
    st7789_job_x = x; st7789_job_y = y; st7789_job_w = w; st7789_job_h = h;
    if (plan.continued) {
        ++st7789_windows.windows_continued;
        return 0;
    }
    x0 = x + st7789_config.x_offset;
    y0 = y + st7789_config.y_offset;
    x1 = x0 + w - 1;
    y1 = st7789_config.y_offset + plan.stream.bottom - 1;
    columns[0] = (uint8_t)(x0 >> 8); columns[1] = (uint8_t)x0;
    columns[2] = (uint8_t)(x1 >> 8); columns[3] = (uint8_t)x1;
    rows[0] = (uint8_t)(y0 >> 8); rows[1] = (uint8_t)y0;
    rows[2] = (uint8_t)(y1 >> 8); rows[3] = (uint8_t)y1;
    if (st7789_command(0x2a, columns, 4) != 0 ||
        st7789_command(0x2b, rows, 4) != 0 ||
        st7789_command(0x2c, NULL, 0) != 0) { return -1; }
    st7789_stream = plan.stream;
    ++st7789_windows.windows_cmd;
    return 0;
}

int st7789_write_async(const void *px, size_t n, st7789_order_t order)
{
    if (!st7789_ready || st7789_async.active ||
        (order != ST7789_ORDER_NATIVE && order != ST7789_ORDER_WIRE) ||
        (px == NULL && n != 0) || n > st7789_remaining) { return st7789_error(); }
    st7789_remaining -= n;
    st7789_async.order = order;
    st7789_async.next = px;
    st7789_async.left = n;
    return n == 0 ? 0 : st7789_start_chunk();
}

#if CC35_VIDEO_PROFILE
int st7789_spi_busy(void)
{
    if (!st7789_spi) { return 0; }
    const SPIWFF3DMA_HWAttrs *attrs = st7789_spi->hwAttrs;
    uint32_t base = attrs->baseAddr;
    uint32_t status = HWREG(base + SPI_O_STA);
    return (status & (SPI_STA_BUSY | SPI_STA_TFE)) != SPI_STA_TFE ||
           (HWREG(base + SPI_O_DMACR) & SPI_DMACR_TXEN) != 0;
}
#endif

#if CC35_VIDEO_XFER == 2
static uint32_t st7789_hdr32_time(void) { return HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U); }

static int st7789_hdr32_dma(const SPIWFF3DMA_HWAttrs *attrs, const uint32_t *source)
{
    unsigned channel = attrs->txDmaChannel;
    uint32_t dma = HOST_DMA_TGT_BASE + channel * DMA_CH_OFFSET;
    uint32_t job = HWREG(dma + HOST_DMA_O_CH0JCTL);
    uint32_t transfer = HWREG(dma + HOST_DMA_O_CH0TCTL);
    uint32_t input = HWREG(dma + HOST_DMA_O_CH0TIPTR);
    uint32_t output = HWREG(dma + HOST_DMA_O_CH0OPTR);
    if (HWREG(dma + HOST_DMA_O_CH0STA) & HOST_DMA_CH0STA_RUN) { return -1; }
    DMAWFF3_clearInterrupt(1u << channel);
    /* IFLS programs interrupts. A TX request can assert with only one
     * slot free, so force exactly one beat after the probe proves empty. */
    DMAWFF3_configureChannel(channel, 1, DMAWFF3_WORD_SIZE_4B,
        DMAWFF3_CONFIG_FORCE_REQ | DMAWFF3_CONFIG_DST_PTR_FIFO | DMAWFF3_CONFIG_TX);
    __asm volatile ("dsb" ::: "memory");
    DMAWFF3_startTransaction(channel, source, (uint32_t *)(attrs->baseAddr + SPI_O_TXFHDR32), 4, false);
    uint32_t start = st7789_hdr32_time();
    uint32_t status;
    do {
        status = HWREG(dma + HOST_DMA_O_CH0STA);
        if (status & (DMA_HW_EVT_EXC | DMA_HW_EVT_TRANS_DONE)) { break; }
    } while (st7789_hdr32_time() - start < 2000u);
    int ok = (status & (HOST_DMA_CH0STA_RUN | DMA_HW_EVT_EXC | DMA_HW_EVT_TRANS_DONE)) ==
             DMA_HW_EVT_TRANS_DONE && !DMAWFF3_getRemainingBytes(channel);
    if (!ok) {
        HWREG(dma + HOST_DMA_O_CH0TCTL2) = DMA_CMD_ABORT;
        start = st7789_hdr32_time();
        while (HWREG(dma + HOST_DMA_O_CH0STA) & HOST_DMA_CH0STA_RUN) {
            if (st7789_hdr32_time() - start >= 2000u) { goto stuck; }
        }
        HWREG(dma + HOST_DMA_O_CH0TCTL2) = DMA_CMD_INIT;
        start = st7789_hdr32_time();
        while ((HWREG(dma + HOST_DMA_O_CH0STA) & (HOST_DMA_CH0STA_RUN | DMA_HW_EVT_EXC)) ||
               (HWREG(dma + HOST_DMA_O_CH0TSTA) & HOST_DMA_CH0TSTA_STA)) {
            if (st7789_hdr32_time() - start >= 2000u) { goto stuck; }
        }
    }
    HWREG(dma + HOST_DMA_O_CH0TIPTR) = input;
    HWREG(dma + HOST_DMA_O_CH0OPTR) = output;
    HWREG(dma + HOST_DMA_O_CH0TCTL) = transfer;
    HWREG(dma + HOST_DMA_O_CH0JCTL) = job;
    DMAWFF3_clearInterrupt(1u << channel);
    return ok ? 0 : -1;

stuck:
    st7789_quiesce_failed = 1;
    return -1;
}

int st7789_hdr32_probe(unsigned bytes, void *dtcm)
{
    unsigned restore_bits = st7789_async.bits;
    if (bytes < 4 || bytes > 128 || (bytes & 3u) || ((uintptr_t)dtcm & 3u) ||
        st7789_memory(dtcm, 4) != ST7789_MEMORY_DTCM || !st7789_ready ||
        st7789_wait() || !st7789_spi || st7789_select_bits(8)) { return -1; }
    const SPIWFF3DMA_HWAttrs *attrs = st7789_spi->hwAttrs;
    uint32_t base = attrs->baseAddr;
    uint32_t *word = dtcm;
    unsigned errors = 0;
    for (unsigned dma = 0; dma < 2 && !st7789_quiesce_failed; ++dma) {
        st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_COMMAND);
        if (st7789_set_window(0, (uint16_t)dma, (uint16_t)(bytes / 2), 1) ||
            HWREG(base + SPI_O_DMACR) || st7789_fifo_idle(base)) { ++errors; break; }
        uint32_t mask = HWREG(base + SPI_O_IMASK);
        uint32_t header = HWREG(base + SPI_O_TXFHDRC);
        Power_setConstraint(PowerWFF3_DISALLOW_SLEEP);
        HWREG(base + SPI_O_IMASK) = 0;
        HWREG(base + SPI_O_TXFHDRC) = 0;
        for (unsigned i = 0; i < bytes && !st7789_quiesce_failed; i += 4) {
            *word = (i & 4u) ? 0x00f8e007u : 0x1f0000f8u;
            uint32_t before = HWREG(base + SPI_O_STA);
            if ((before & (SPI_STA_TFE | SPI_STA_BUSY)) != SPI_STA_TFE) { ++errors; break; }
            int io_error = 0;
            if (dma) { io_error = st7789_hdr32_dma(attrs, word); }
            else { HWREG(base + SPI_O_TXFHDR32) = *word; }
            uint32_t after = HWREG(base + SPI_O_STA);
            uint32_t start = st7789_hdr32_time();
            unsigned received = 0;
            uint32_t wire;
            do {
                wire = HWREG(base + SPI_O_STA);
                if (!(wire & SPI_STA_RFE)) {
                    (void)HWREG(base + SPI_O_RXDATA);
                    ++received;
                } else if (received >= 4 && (wire & (SPI_STA_BUSY | SPI_STA_TFE)) == SPI_STA_TFE) {
                    break;
                }
            } while (st7789_hdr32_time() - start < 2000u);
            uint32_t hdr = HWREG(base + SPI_O_TXFHDRC), ris = HWREG(base + SPI_O_RIS);
            int bad = io_error || received != 4 || (wire & (SPI_STA_BUSY | SPI_STA_TFE)) != SPI_STA_TFE ||
                      (hdr & SPI_TXFHDRC_HDRIGN) || (ris & SPI_RIS_RXOVF);
            errors += bad != 0;
            char line[184];
            snprintf(line, sizeof(line),
                "LCD HDR32 path=%s offset=%u word=%08lx sta_before=%02lx sta_after=%02lx rx_frames=%u hdr=%02lx ris=%03lx error=%u\r\n",
                dma ? "dma" : "cpu", i, (unsigned long)*word, (unsigned long)before, (unsigned long)after,
                received, (unsigned long)hdr, (unsigned long)ris, bad != 0);
            cc35_console_write(line);
        }
        int idle = st7789_fifo_idle(base) == 0;
        if (!idle || st7789_quiesce_failed) {
            HWREG(base + SPI_O_CTL1) &= ~SPI_CTL1_EN_M;
            ++errors;
        }
        HWREG(base + SPI_O_TXFHDRC) = header;
        HWREG(base + SPI_O_ICLR) = SPI_ICLR_RXOVF | SPI_ICLR_PER | SPI_ICLR_RTOUT |
            SPI_ICLR_RX | SPI_ICLR_TX | SPI_ICLR_TXEMPTY | SPI_ICLR_IDLE | SPI_ICLR_DMARX | SPI_ICLR_DMATX;
        HwiP_clearInterrupt(attrs->intNum);
        HWREG(base + SPI_O_IMASK) = mask;
        st7789_remaining = 0;
        st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_COMMAND);
        Power_releaseConstraint(PowerWFF3_DISALLOW_SLEEP);
        if (!idle) { break; }
    }
    if (!st7789_quiesce_failed && restore_bits != 8 && st7789_select_bits(restore_bits)) { ++errors; }
    return errors ? -1 : 0;
}
#endif

int st7789_fill(uint16_t color)
{
    st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_FILL);
    if (st7789_set_window(0, 0, st7789_config.width, st7789_config.height) != 0 ||
        st7789_select_bits(16) != 0) { return -1; }
    /* Fill uses its own transfer path, outside cursor accounting. */
    st7789_stream_invalidate(&st7789_stream, ST7789_INVALID_FILL);
    st7789_async.order = ST7789_ORDER_NATIVE;
    st7789_async.staged = 0;
    for (size_t i = 0; i < ST7789_CHUNK_BYTES / 2; ++i) { st7789_tx[i] = color; }
    while (st7789_remaining != 0) {
        size_t n = st7789_chunk_pixels(st7789_remaining);
        if (st7789_transfer(n * 2) != 0) { return -1; }
        st7789_remaining -= n;
    }
    return 0;
}
