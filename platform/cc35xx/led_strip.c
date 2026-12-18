#include "led_strip.h"
#include "led_fx.h"
#include "sys_stats.h"
#include "bringup.h"
#include "spi0_guard.h"
#include <stdio.h>
#include <string.h>
#ifdef LED_STRIP_HOST_TEST
#include "xflash_fake.h"
#else
#include <FreeRTOS.h>
#include <queue.h>
#include <task.h>
#include <ti/drivers/SPI.h>
#include <ti/drivers/dpl/ClockP.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_systim.h>
#include "ti_drivers_config.h"
#endif

_Static_assert(CONFIG_GPIO_SPI_XFLASH_PICO == 29, "LED strip expects BP.15 (1.8 V)");

/* SPIWFF3DMA rounds the divider up. 80 MHz / (2 * 6) gives 150 ns per
 * SPI bit. Each byte starts high and ends low, including across DMA words. */
#define LED_STRIP_HZ 6666667u
#define LED_STRIP_PAD 256u
#define LED_STRIP_STACK_BYTES 2048u
#define LED_STRIP_REPLY_MS 250u

typedef struct {
    enum { LED_STRIP_MODE, LED_STRIP_BRIGHT, LED_STRIP_STATUS } op;
    led_strip_mode_t mode;
    unsigned brightness;
} led_strip_request_t;

typedef struct {
    led_strip_mode_t mode;
    led_fx_t effect;
    unsigned brightness;
    uint32_t frames, errors, max_transfer_us, max_gap_us;
} led_strip_status_t;

typedef struct {
    int ok;
    led_strip_status_t status;
} led_strip_reply_t;

static StackType_t led_strip_stack[LED_STRIP_STACK_BYTES / sizeof(StackType_t)]
    __attribute__((section(".internalRAM.bss.ledstack"), aligned(8)));
static StaticTask_t led_strip_task_state;
static StaticQueue_t led_strip_request_state, led_strip_reply_state;
static uint8_t led_strip_request_storage[sizeof(led_strip_request_t)];
static uint8_t led_strip_reply_storage[sizeof(led_strip_reply_t)];
static QueueHandle_t led_strip_requests, led_strip_replies;
static bool led_strip_pending; /* Console only. */
static led_fx_inputs_t led_strip_inputs; /* Shared with producers. */

/* Only the LED task touches the driver and animation state. The
 * zero-initialized ends provide 307.2 us low each even if the shifter
 * pulls the wire high while SPI is idle. */
static uint8_t led_strip_wire[2 * LED_STRIP_PAD + 24 * LED_STRIP_COUNT]
    __attribute__((section(".internalRAM.bss"), aligned(4)));
static SPI_Handle led_strip_spi;
static led_strip_status_t led_strip_status;
static uint32_t led_strip_start_ms, led_strip_last_us;
static bool led_strip_have_last;
static TickType_t led_strip_due;

static uint32_t led_strip_now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

void led_strip_ota(led_strip_ota_phase_t phase, unsigned permille)
{
    taskENTER_CRITICAL();
    /* An immediate return to idle must not erase the result indication. */
    if (phase != LED_STRIP_OTA_IDLE || (led_strip_inputs.phase != LED_STRIP_OTA_PASSED &&
                                       led_strip_inputs.phase != LED_STRIP_OTA_FAILED)) {
        led_strip_inputs.phase = phase;
        led_strip_inputs.phase_ms = led_strip_now_ms();
        led_strip_inputs.permille = permille > 1000u ? 1000u : permille;
    }
    taskEXIT_CRITICAL();
}

void led_strip_fan(unsigned duty_pct)
{
    taskENTER_CRITICAL();
    led_strip_inputs.duty_pct = duty_pct > 100u ? 100u : duty_pct;
    taskEXIT_CRITICAL();
}

void (led_strip_ambient)(const uint32_t rgb[LED_STRIP_COUNT])
{
    /* Playback is the sole ambient writer. Resolve an interrupted fade
     * outside the critical section, at full brightness like the LED task. */
    uint32_t now = led_strip_now_ms();
    bool fresh = led_strip_inputs.have_ambient &&
                 now - led_strip_inputs.ambient_ms < LED_FX_AMBIENT_MS;
    uint32_t colors[LED_STRIP_COUNT], from[LED_STRIP_COUNT];
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        colors[i] = rgb[i] & 0xffffffu;
    }
    bool changed = !fresh || memcmp(colors, led_strip_inputs.ambient_colors, sizeof(colors)) != 0;
    if (changed && fresh) { led_fx_ambient(&led_strip_inputs, now, from); }

    taskENTER_CRITICAL();
    if (changed) {
        if (fresh) { memcpy(led_strip_inputs.ambient_from, from, sizeof(from)); }
        memcpy(led_strip_inputs.ambient_colors, colors, sizeof(colors));
        led_strip_inputs.ambient_changed_ms = now;
        led_strip_inputs.ambient_blend = fresh;
        led_strip_inputs.ambient_columns = true;
    }
    led_strip_inputs.ambient_ms = now;
    led_strip_inputs.have_ambient = true;
    taskEXIT_CRITICAL();
}

static bool led_strip_running(led_strip_mode_t mode)
{
    return mode == LED_STRIP_AUTO || mode == LED_STRIP_RUN;
}

static void led_strip_encode(const uint32_t *rgb)
{
    uint8_t *dest = led_strip_wire + LED_STRIP_PAD;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        uint32_t grb = ((rgb[i] & 0xff00u) << 8) | ((rgb[i] >> 8) & 0xff00u) | (rgb[i] & 0xffu);
        for (uint32_t bit = 1u << 23; bit; bit >>= 1) {
            *dest++ = (grb & bit) ? 0xf8u : 0xc0u;
        }
    }
}

static int led_strip_send(const uint32_t *rgb)
{
    led_strip_encode(rgb);
    /* The LCD driver's SDK open can reset SPI0. Guard the whole job, as
     * for xflash. A blocking DMA job sleeps on the SDK completion semaphore. */
    (void)spi0_guard_take();
    if (!led_strip_spi) {
        SPI_Params params;
        SPI_Params_init(&params);
        params.mode = SPI_CONTROLLER;
        params.transferMode = SPI_MODE_BLOCKING;
        params.frameFormat = SPI_POL0_PHA1;
        params.bitRate = LED_STRIP_HZ;
        params.dataSize = 8;
        uint32_t tick_us = ClockP_getSystemTickPeriod();
        params.transferTimeout = 1u + 20000u / tick_us;
        led_strip_spi = SPI_open(CONFIG_SPI_XFLASH, &params);
    }
    SPI_Transaction job = {0};
    job.txBuf = led_strip_wire;
    job.count = sizeof(led_strip_wire);
    uint32_t start = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
    int ok = led_strip_spi && SPI_transfer(led_strip_spi, &job) &&
             job.status == SPI_TRANSFER_COMPLETED && job.count == sizeof(led_strip_wire);
    uint32_t elapsed = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) - start;
    if (!ok && led_strip_spi) {
        SPI_close(led_strip_spi);
        led_strip_spi = NULL;
    }
    spi0_guard_give();
    if (!ok) {
        ++led_strip_status.errors;
        led_strip_status.mode = LED_STRIP_OFF;
        led_strip_status.effect = LED_FX_OFF;
        return 0;
    }
    if (elapsed > led_strip_status.max_transfer_us) { led_strip_status.max_transfer_us = elapsed; }
    ++led_strip_status.frames;
    return 1;
}

static int led_strip_frame(void)
{
    uint32_t rgb[LED_STRIP_COUNT];
    taskENTER_CRITICAL();
    led_fx_inputs_t inputs = led_strip_inputs;
    taskEXIT_CRITICAL();
    inputs.start_ms = led_strip_start_ms;
    led_strip_status.effect = led_fx_render(&inputs, led_strip_now_ms(), led_strip_status.mode,
                                            led_strip_status.brightness, rgb);
    if (!led_strip_send(rgb)) { return 0; }
    if (led_strip_running(led_strip_status.mode)) {
        uint32_t now = sys_stats_now_us();
        uint32_t gap = now - led_strip_last_us;
        if (led_strip_have_last && gap > led_strip_status.max_gap_us) {
            led_strip_status.max_gap_us = gap;
        }
        led_strip_last_us = now;
        led_strip_have_last = true;

        /* Keep the absolute cadence through normal DMA latency. If even
         * the next deadline has passed, start a new period without catch-up. */
        led_strip_due += pdMS_TO_TICKS(LED_STRIP_PERIOD_MS);
        TickType_t tick = xTaskGetTickCount();
        if ((int32_t)(tick - led_strip_due) >= 0) {
            led_strip_due = tick + pdMS_TO_TICKS(LED_STRIP_PERIOD_MS);
        }
    }
    return 1;
}

static int led_strip_set_mode(led_strip_mode_t mode)
{
    led_strip_status.mode = mode;
    if (led_strip_running(mode)) {
        led_strip_status.max_gap_us = 0;
        led_strip_have_last = false;
        led_strip_due = xTaskGetTickCount();
        led_strip_start_ms = led_strip_due * portTICK_PERIOD_MS;
    }
    return led_strip_frame();
}

static void led_strip_service(void)
{
    TickType_t wait = portMAX_DELAY;
    if (led_strip_running(led_strip_status.mode)) {
        TickType_t remaining = led_strip_due - xTaskGetTickCount();
        wait = (int32_t)remaining > 0 ? remaining : 0;
    }
    led_strip_request_t request;
    if (xQueueReceive(led_strip_requests, &request, wait) == pdTRUE) {
        led_strip_reply_t reply;
        reply.ok = 1;
        if (request.op == LED_STRIP_MODE) {
            reply.ok = led_strip_set_mode(request.mode);
        } else if (request.op == LED_STRIP_BRIGHT) {
            led_strip_status.brightness = request.brightness;
            if (led_strip_status.mode == LED_STRIP_TEST) { reply.ok = led_strip_frame(); }
        }
        reply.status = led_strip_status;
        (void)xQueueSend(led_strip_replies, &reply, 0);
    }
    /* A stream of status requests must not starve a due frame. */
    if (led_strip_running(led_strip_status.mode) && (int32_t)(xTaskGetTickCount() - led_strip_due) >= 0) {
        (void)led_strip_frame();
    }
}

static void led_strip_task(void *arg)
{
    (void)arg;
    led_strip_status.brightness = 25;
    (void)led_strip_set_mode(LED_STRIP_AUTO);
    for (;;) { led_strip_service(); }
}

int led_strip_start(void)
{
    led_strip_requests = xQueueCreateStatic(1, sizeof(led_strip_request_t), led_strip_request_storage,
                                            &led_strip_request_state);
    led_strip_replies = xQueueCreateStatic(1, sizeof(led_strip_reply_t), led_strip_reply_storage,
                                           &led_strip_reply_state);
    if (!led_strip_requests || !led_strip_replies ||
        !xTaskCreateStatic(led_strip_task, "led", sizeof(led_strip_stack) / sizeof(StackType_t),
                           NULL, CC35_PRIO_LED, led_strip_stack, &led_strip_task_state)) {
        led_strip_requests = NULL;
        return -1;
    }
    return 0;
}

static int led_strip_submit(const led_strip_request_t *request, led_strip_reply_t *reply)
{
    /* Only one console request may be outstanding. Discard its late
     * reply before accepting another, even if the operation was identical. */
    if (led_strip_pending && xQueueReceive(led_strip_replies, reply, 0) == pdTRUE) {
        led_strip_pending = false;
    }
    if (led_strip_pending || !led_strip_requests || xQueueSend(led_strip_requests, request, 0) != pdTRUE) {
        return 0;
    }
    led_strip_pending = true;
    if (xQueueReceive(led_strip_replies, reply, pdMS_TO_TICKS(LED_STRIP_REPLY_MS)) != pdTRUE) {
        return 0;
    }
    led_strip_pending = false;
    return 1;
}

void led_strip_help(void)
{
    cc35_console_write("LED AUTO | RUN | TEST | OFF | BRIGHT <0-100> | STATUS (SPI0 GPIO29 BP.15 1.8V)\r\n");
}

static void led_strip_report(const led_strip_status_t *status)
{
    static const char *const modes[] = {"auto", "run", "test", "off"};
    static const char *const effects[] = {"fan", "ambient", "ota", "chase", "test", "off"};
    char report[192];
    snprintf(report, sizeof(report),
             "LED running=%d frames=%lu errors=%lu max_transfer_us=%lu mode=%s effect=%s bright=%u max_gap_us=%lu\r\n",
             led_strip_running(status->mode), (unsigned long)status->frames, (unsigned long)status->errors,
             (unsigned long)status->max_transfer_us, modes[status->mode], effects[status->effect],
             status->brightness, (unsigned long)status->max_gap_us);
    cc35_console_write(report);
}

int led_strip_command(const char *line)
{
    if (strncmp(line, "LED", 3) || (line[3] && line[3] != ' ')) { return 0; }
    led_strip_request_t request = {0};
    led_strip_reply_t reply;
    if (!strcmp(line, "LED STATUS")) { request.op = LED_STRIP_STATUS; }
    else if (!strcmp(line, "LED AUTO")) { request.mode = LED_STRIP_AUTO; }
    else if (!strcmp(line, "LED RUN")) { request.mode = LED_STRIP_RUN; }
    else if (!strcmp(line, "LED TEST")) { request.mode = LED_STRIP_TEST; }
    else if (!strcmp(line, "LED OFF")) { request.mode = LED_STRIP_OFF; }
    else if (!strncmp(line, "LED BRIGHT ", 11) && line[11]) {
        request.op = LED_STRIP_BRIGHT;
        for (const char *p = line + 11; *p; ++p) {
            if (*p < '0' || *p > '9') { led_strip_help(); return 1; }
            request.brightness = request.brightness * 10u + (unsigned)(*p - '0');
            if (request.brightness > 100u) { led_strip_help(); return 1; }
        }
    } else {
        led_strip_help();
        return 1;
    }
    if (!led_strip_submit(&request, &reply)) { cc35_console_write("LED ERROR busy\r\n"); }
    else if (request.op == LED_STRIP_STATUS) { led_strip_report(&reply.status); }
    else { cc35_console_write(reply.ok ? "LED OK\r\n" : "LED ERROR SPI0\r\n"); }
    return 1;
}
