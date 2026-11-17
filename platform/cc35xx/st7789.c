#include "st7789.h"
#include "bringup.h"
#include "prof.h"
#include <ti/drivers/GPIO.h>
#include <ti/drivers/SPI.h>
#include <ti/drivers/spi/SPIWFF3DMA.h>
#include <ti/drivers/dpl/ClockP.h>
#include <ti/drivers/dpl/HwiP.h>
#include <FreeRTOS.h>
#include <semphr.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(inc/hw_types.h)
#include DeviceFamily_constructPath(inc/hw_spi.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include "ti_drivers_config.h"

/* SPIWFF3DMA.c MAX_DMA_TRANSFER_AMOUNT = 0x3fff bytes. Keep whole pixels.
 * Explicit RX avoids DMA to the generated driver's DTCM scratch member. */
#define ST7789_CHUNK_BYTES 16382u
static uint16_t st7789_tx[16384 / 2]
    __attribute__((section(".internalRAM.bss.lcd"), aligned(32)));
/* Explicit RX storage avoids the SDK's DTCM scratch at both frame widths. */
static uint16_t st7789_rx[16384 / 2]
    __attribute__((section(".internalRAM.bss.lcd"), aligned(32)));
static SPI_Handle st7789_spi;
static st7789_config_t st7789_config;
static uint32_t st7789_clock;
static size_t st7789_remaining;
static int st7789_ready;

/* The transaction must outlive SPI_transfer(), including an immediate callback. */
static struct {
    SPI_Transaction transaction;
    StaticSemaphore_t semaphore;
    SemaphoreHandle_t done;
    const uint8_t *next;
    st7789_order_t order;
    size_t left, frames;
    uint32_t switch_cycles;
    unsigned bits;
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

static void st7789_callback(SPI_Handle handle, SPI_Transaction *transaction)
{
    (void)handle;
    (void)transaction;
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

static int st7789_error(void)
{
    st7789_remaining = 0;
    st7789_ready = 0;
    st7789_async.left = 0;
    return -1;
}

static int st7789_start(const void *buffer, size_t bytes)
{
    SPI_Transaction *transaction = &st7789_async.transaction;
    if (st7789_spi == NULL || bytes > (st7789_async.bits == 16 ? 16382u : 16383u) ||
        (st7789_async.bits == 16 &&
         (((uintptr_t)buffer & 1u) || (bytes & 1u) ||
          st7789_memory(buffer, bytes) != ST7789_MEMORY_DMEM))) { return st7789_error(); }
    st7789_continuous_cs();
    /* Static storage starts zeroed; SPIWFF3DMA rewrites status/nextPtr. */
    transaction->count = bytes / (st7789_async.bits / 8);
    transaction->txBuf = (void *)buffer;
    transaction->rxBuf = st7789_rx;
    st7789_async.frames = transaction->count;
    st7789_async.active = 1;
    if (!SPI_transfer(st7789_spi, transaction)) {
        st7789_async.active = 0;
        return st7789_error();
    }
    return 0;
}

static int st7789_start_chunk(void)
{
    size_t count = st7789_chunk_pixels(st7789_async.left);
    const uint8_t *source = st7789_async.next;
    st7789_memory_t memory = st7789_memory(source, count * 2);
    st7789_dma_plan_t plan = st7789_dma_plan(memory, st7789_async.order);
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
        xSemaphoreTake(st7789_async.done, portMAX_DELAY);
        st7789_async.active = 0;
        if (st7789_async.transaction.status != SPI_TRANSFER_COMPLETED ||
            st7789_async.transaction.count != st7789_async.frames) {
            return st7789_error();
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

static int st7789_command(uint8_t command, const uint8_t *data, size_t n)
{
    uint8_t *bytes = (uint8_t *)st7789_tx;
    if (st7789_select_bits(8) != 0) { return -1; }
    GPIO_write(CONFIG_LCD_DC, 0);
    bytes[0] = command;
    if (st7789_transfer(1) != 0) { return -1; }
    GPIO_write(CONFIG_LCD_DC, 1);
    if (n != 0) {
        for (size_t i = 0; i < n; ++i) { bytes[i] = data[i]; }
        return st7789_transfer(n);
    }
    return 0;
}

static int st7789_open(uint32_t hz, unsigned bits)
{
    SPI_Params params;
    ClockP_FreqHz cpu;
    const SPIWFF3DMA_HWAttrs *attrs;
    uint32_t prescaler, scr;
    if (st7789_async.done == NULL) {
        st7789_async.done = xSemaphoreCreateBinaryStatic(&st7789_async.semaphore);
        if (st7789_async.done == NULL) { return st7789_error(); }
    }
    st7789_clock = 0;
    if (st7789_spi != NULL) {
        SPI_close(st7789_spi);
        st7789_spi = NULL;
    }
    SPI_init();
    SPI_Params_init(&params);
    params.mode = SPI_CONTROLLER;
    params.transferMode = SPI_MODE_CALLBACK;
    params.transferCallbackFxn = st7789_callback;
    params.frameFormat = SPI_POL0_PHA0;
    params.dataSize = bits;
    params.bitRate = hz;
    st7789_spi = SPI_open(CONFIG_SPI_LCD, &params);
    if (st7789_spi == NULL) {
        st7789_ready = 0;
        return -1;
    }
    attrs = st7789_spi->hwAttrs;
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
    if (config == NULL) { return -1; }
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
    if (st7789_wait() != 0) { return -1; }
    st7789_async.switch_cycles = 0;
    st7789_remaining = 0;
    if (!st7789_ready || w == 0 || h == 0 ||
        (uint32_t)x + w > st7789_config.width ||
        (uint32_t)y + h > st7789_config.height) { return -1; }
    x0 = x + st7789_config.x_offset;
    y0 = y + st7789_config.y_offset;
    x1 = x0 + w - 1;
    y1 = y0 + h - 1;
    columns[0] = (uint8_t)(x0 >> 8); columns[1] = (uint8_t)x0;
    columns[2] = (uint8_t)(x1 >> 8); columns[3] = (uint8_t)x1;
    rows[0] = (uint8_t)(y0 >> 8); rows[1] = (uint8_t)y0;
    rows[2] = (uint8_t)(y1 >> 8); rows[3] = (uint8_t)y1;
    if (st7789_command(0x2a, columns, 4) != 0 ||
        st7789_command(0x2b, rows, 4) != 0 ||
        st7789_command(0x2c, NULL, 0) != 0) { return -1; }
    st7789_remaining = (size_t)w * h;
    return 0;
}

int st7789_write_async(const void *px, size_t n, st7789_order_t order)
{
    if (!st7789_ready || st7789_async.active ||
        (order != ST7789_ORDER_NATIVE && order != ST7789_ORDER_WIRE) ||
        (px == NULL && n != 0) || n > st7789_remaining) { return -1; }
    st7789_remaining -= n;
    st7789_async.order = order;
    st7789_async.next = px;
    st7789_async.left = n;
    return n == 0 ? 0 : st7789_start_chunk();
}

int st7789_fill(uint16_t color)
{
    if (st7789_set_window(0, 0, st7789_config.width, st7789_config.height) != 0 ||
        st7789_select_bits(16) != 0) { return -1; }
    for (size_t i = 0; i < ST7789_CHUNK_BYTES / 2; ++i) { st7789_tx[i] = color; }
    while (st7789_remaining != 0) {
        size_t n = st7789_chunk_pixels(st7789_remaining);
        if (st7789_transfer(n * 2) != 0) { return -1; }
        st7789_remaining -= n;
    }
    return 0;
}
