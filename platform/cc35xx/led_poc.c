#include "led_poc.h"
#include "bringup.h"
#include "spi0_guard.h"
#include <stdio.h>
#include <string.h>
#ifdef LED_POC_HOST_TEST
#include "xflash_fake.h"
#else
#include <ti/drivers/SPI.h>
#include <ti/drivers/dpl/ClockP.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_systim.h>
#include "ti_drivers_config.h"
#endif

_Static_assert(CONFIG_GPIO_SPI_XFLASH_PICO == 29, "LED bench expects BP.15 (1.8 V)");

/* SPIWFF3DMA rounds the divider up. 80 MHz / (2 * 6) gives 150 ns per
 * SPI bit. Each byte starts high and ends low, including across DMA words. */
#define LED_POC_HZ 6666667u
#define LED_POC_COUNT 6u
#define LED_POC_PAD 256u
#define LED_POC_MS 33u

/* One console owner. The zero-initialized ends provide 307.2 us low each
 * even if the shifter pulls the wire high while SPI is idle. */
static uint8_t led_poc_wire[2 * LED_POC_PAD + 24 * LED_POC_COUNT]
    __attribute__((section(".internalRAM.bss"), aligned(4)));
static SPI_Handle led_poc_spi;
static uint32_t led_poc_frames, led_poc_errors, led_poc_last_ms, led_poc_max_us;
static unsigned led_poc_phase;
static int led_poc_running;

static void led_poc_encode(const uint32_t *rgb)
{
    uint8_t *dest = led_poc_wire + LED_POC_PAD;
    for (unsigned i = 0; i < LED_POC_COUNT; ++i) {
        uint32_t grb = ((rgb[i] & 0xff00u) << 8) | ((rgb[i] >> 8) & 0xff00u) | (rgb[i] & 0xffu);
        for (uint32_t bit = 1u << 23; bit; bit >>= 1) {
            *dest++ = (grb & bit) ? 0xf8u : 0xc0u;
        }
    }
}

static int led_poc_send(const uint32_t *rgb)
{
    led_poc_encode(rgb);
    /* The LCD driver's SDK open can reset SPI0. Guard the whole job, as
     * for xflash. A blocking DMA job sleeps on the SDK completion semaphore. */
    (void)spi0_guard_take();
    if (!led_poc_spi) {
        SPI_Params params;
        SPI_Params_init(&params);
        params.mode = SPI_CONTROLLER;
        params.transferMode = SPI_MODE_BLOCKING;
        params.frameFormat = SPI_POL0_PHA1;
        params.bitRate = LED_POC_HZ;
        params.dataSize = 8;
        uint32_t tick_us = ClockP_getSystemTickPeriod();
        params.transferTimeout = 1u + 20000u / tick_us;
        led_poc_spi = SPI_open(CONFIG_SPI_XFLASH, &params);
    }
    SPI_Transaction job = {0};
    job.txBuf = led_poc_wire;
    job.count = sizeof(led_poc_wire);
    uint32_t start = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
    int ok = led_poc_spi && SPI_transfer(led_poc_spi, &job) &&
             job.status == SPI_TRANSFER_COMPLETED && job.count == sizeof(led_poc_wire);
    uint32_t elapsed = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) - start;
    if (!ok && led_poc_spi) {
        SPI_close(led_poc_spi);
        led_poc_spi = NULL;
    }
    spi0_guard_give();
    if (!ok) {
        ++led_poc_errors;
        led_poc_running = 0;
        return 0;
    }
    if (elapsed > led_poc_max_us) { led_poc_max_us = elapsed; }
    ++led_poc_frames;
    return 1;
}

static int led_poc_step(uint32_t now_ms)
{
    /* Crossfade between adjacent pixels. A slow console skips missed
     * deadlines instead of sending a burst of catch-up frames. */
    uint32_t rgb[LED_POC_COUNT] = {0};
    unsigned pixel = led_poc_phase / 8u, level = (led_poc_phase % 8u) * 4u;
    rgb[pixel] = (32u - level) * 0x000101u;
    rgb[(pixel + 1u) % LED_POC_COUNT] = level * 0x000101u;
    led_poc_phase = (led_poc_phase + 1u) % (8u * LED_POC_COUNT);
    led_poc_last_ms = now_ms;
    return led_poc_send(rgb);
}

void led_poc_poll(uint32_t now_ms)
{
    if (led_poc_running && now_ms - led_poc_last_ms >= LED_POC_MS) {
        (void)led_poc_step(now_ms);
    }
}

void led_poc_help(void)
{
    cc35_console_write("LED TEST | RUN | OFF | STATUS (SPI0 GPIO29 BP.15 1.8V)\r\n");
}

int led_poc_command(const char *line, uint32_t now_ms)
{
    static const uint32_t colors[LED_POC_COUNT] = {
        0x200000, 0x002000, 0x000020, 0x202000, 0x002020, 0x200020
    };
    static const uint32_t black[LED_POC_COUNT] = {0};
    if (strncmp(line, "LED", 3) || (line[3] && line[3] != ' ')) { return 0; }
    int ok;
    if (!strcmp(line, "LED STATUS")) {
        char report[128];
        snprintf(report, sizeof(report), "LED running=%d frames=%lu errors=%lu max_transfer_us=%lu\r\n",
                 led_poc_running, (unsigned long)led_poc_frames, (unsigned long)led_poc_errors,
                 (unsigned long)led_poc_max_us);
        cc35_console_write(report);
        return 1;
    } else if (!strcmp(line, "LED RUN")) {
        led_poc_phase = 0;
        led_poc_running = 1;
        ok = led_poc_step(now_ms);
    } else if (!strcmp(line, "LED TEST") || !strcmp(line, "LED OFF")) {
        led_poc_running = 0;
        ok = led_poc_send(!strcmp(line, "LED TEST") ? colors : black);
    } else {
        led_poc_help();
        return 1;
    }
    cc35_console_write(ok ? "LED OK\r\n" : "LED ERROR SPI0\r\n");
    return 1;
}
