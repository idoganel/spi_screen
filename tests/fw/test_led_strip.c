#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "xflash_fake.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

/* Run the real task up to its first wait, then drive one queue wait at a
 * time. The SPI clock, RTC and FreeRTOS ticks can advance independently. */
typedef uint32_t TickType_t;
typedef uint32_t StackType_t;
typedef unsigned StaticTask_t;
typedef struct { void *data; size_t size; bool full; } StaticQueue_t;
typedef StaticQueue_t *QueueHandle_t;
#define portTICK_PERIOD_MS 1u
#define pdMS_TO_TICKS(ms) (ms)
static uint32_t ticks, rtc, last_wait;
static bool booting, stalled;
static jmp_buf first_wait;
static TickType_t xTaskGetTickCount(void) { return ticks; }
static QueueHandle_t xQueueCreateStatic(unsigned count, size_t size, void *data, StaticQueue_t *q)
{
    CHECK(count == 1);
    q->data = data;
    q->size = size;
    return q;
}
static int xTaskCreateStatic(void (*entry)(void *), const char *name, size_t depth, void *arg,
                             unsigned priority, StackType_t *stack, StaticTask_t *state)
{
    CHECK(!strcmp(name, "led") && depth && stack && state && priority == 7);
    booting = true;
    if (!setjmp(first_wait)) { entry(arg); }
    booting = false;
    return 1;
}
static int xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    CHECK(!wait && !q->full);
    memcpy(q->data, item, q->size);
    q->full = true;
    return pdTRUE;
}
static int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);

/* Simulate a board built with non-default mounting settings. */
#define CC35_LED_RING_TOP 3
#define CC35_LED_RING_CW 0
#include "../../platform/cc35xx/led_strip.c"

static int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    if (q == led_strip_requests) {
        last_wait = wait;
        if (booting) { longjmp(first_wait, 1); }
    } else if (wait) {
        CHECK(wait == 250 && q == led_strip_replies);
        if (!stalled) { led_strip_service(); }
    }
    if (!q->full) { return 0; }
    memcpy(item, q->data, q->size);
    q->full = false;
    return pdTRUE;
}

uint32_t sys_stats_now_us(void) { return rtc; }

static SPI_Config port;
static unsigned locked, opens, jobs, fail;
static uint32_t timer, pixels[LED_STRIP_COUNT];
static char response[384];

void cc35_console_write(const char *text)
{
    CHECK(!locked);
    snprintf(response, sizeof(response), "%s", text);
}
uint32_t spi0_guard_take(void) { CHECK(!locked); locked = 1; return 0; }
void spi0_guard_give(void) { CHECK(locked); locked = 0; }
uint32_t ClockP_getSystemTickPeriod(void) { return 1000; }
uint32_t *xflash_fake_register(uint32_t address) { CHECK(address == SYSTIM_BASE); return &timer; }
void SPI_Params_init(SPI_Params *p) { memset(p, 0, sizeof(*p)); }
SPI_Handle SPI_open(unsigned index, const SPI_Params *p)
{
    CHECK(locked && index == CONFIG_SPI_XFLASH);
    CHECK(p->transferMode == SPI_MODE_BLOCKING && p->mode == SPI_CONTROLLER);
    CHECK(p->dataSize == 8 && p->frameFormat == SPI_POL0_PHA1);
    CHECK(p->bitRate == 6666667 && p->transferTimeout == 21);
    ++opens;
    return fail == 1 ? NULL : &port;
}
void SPI_close(SPI_Handle h) { CHECK(locked && h == &port && fail); }
bool SPI_transfer(SPI_Handle h, SPI_Transaction *t)
{
    CHECK(locked && h == &port && t->count == 896 && !t->rxBuf);
    const uint8_t *wire = t->txBuf;
    for (unsigned i = 0; i < 256; ++i) {
        CHECK(wire[i] == 0 && wire[t->count - 256 + i] == 0);
    }
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        pixels[i] = 0;
        for (unsigned b = 0; b < 24; ++b) {
            uint8_t symbol = wire[256 + i * 24 + b];
            CHECK(symbol == 0xc0 || symbol == 0xf8);
            pixels[i] = (pixels[i] << 1) | (symbol == 0xf8 ? 1u : 0u);
        }
    }
    ++jobs;
    timer += 1076;
    t->status = fail == 2 ? SPI_TRANSFER_FAILED : SPI_TRANSFER_COMPLETED;
    if (fail == 3) { --t->count; }
    return fail != 4;
}

static void test_effects(void)
{
    uint32_t rgb[LED_STRIP_COUNT];
    led_fx_inputs_t inputs = {0};
    CHECK(led_fx_render(&inputs, 0, LED_STRIP_AUTO, 25, rgb) == LED_FX_FAN);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(rgb[i] == 0x002020); }
    inputs.have_ambient = true;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { inputs.ambient_colors[i] = 0xff8004; }
    inputs.ambient_ms = UINT32_MAX - 100;
    CHECK(led_fx_render(&inputs, 148, LED_STRIP_AUTO, 25, rgb) == LED_FX_AMBIENT);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(rgb[i] == 0x3f2001); }
    CHECK(led_fx_render(&inputs, 149, LED_STRIP_AUTO, 25, rgb) == LED_FX_FAN);
    inputs.ambient_ms = 5000;
    for (unsigned phase = LED_STRIP_OTA_VERIFYING; phase <= LED_STRIP_OTA_WRITING; ++phase) {
        inputs.phase = (led_strip_ota_phase_t)phase;
        CHECK(led_fx_render(&inputs, 5000, LED_STRIP_AUTO, 100, rgb) == LED_FX_OTA);
        CHECK(led_fx_render(&inputs, 5000, LED_STRIP_RUN, 100, rgb) == LED_FX_CHASE);
    }
    inputs.phase_ms = UINT32_MAX - 999;
    inputs.ambient_ms = 1999;
    for (unsigned phase = LED_STRIP_OTA_PASSED; phase <= LED_STRIP_OTA_FAILED; ++phase) {
        inputs.phase = (led_strip_ota_phase_t)phase;
        CHECK(led_fx_render(&inputs, 1999, LED_STRIP_AUTO, 0, rgb) == LED_FX_OTA);
        for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(!rgb[i]); }
        CHECK(led_fx_render(&inputs, 2000, LED_STRIP_AUTO, 100, rgb) == LED_FX_AMBIENT);
        CHECK(rgb[0] == inputs.ambient_colors[0]);
        CHECK(led_fx_render(&inputs, 2249, LED_STRIP_AUTO, 25, rgb) == LED_FX_FAN);
    }
}

static void test_chase(void)
{
    led_fx_inputs_t in = {.start_ms = UINT32_MAX - 350u};
    uint32_t rgb[LED_STRIP_COUNT];
    for (unsigned step = 0; step <= LED_STRIP_COUNT; ++step) {
        led_fx_chase(&in, in.start_ms + step * 125u, rgb);
        for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
            unsigned d = (i + LED_STRIP_COUNT - step) % LED_STRIP_COUNT;
            uint32_t expected = d == 0 ? 0x008080u : (d == 1 || d == LED_STRIP_COUNT - 1) ? 0x004040u : 0;
            CHECK(rgb[i] == expected);
        }
    }
}

static void check_pattern(unsigned red, unsigned green, unsigned blue)
{
    CHECK(!strcmp(response, "LED OK\r\n"));
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        /* The mock decodes the actual GRB chain, after brightness and mapping. */
        uint32_t grb = i == red ? 0x002000u : i == green ? 0x200000u : i == blue ? 0x000020u : 0x040404u;
        CHECK(pixels[i] == grb);
    }
}

static void test_commands(void)
{
    CHECK(!led_strip_command("LCD TEST"));
    CHECK(led_strip_command("LED RUN") && !strcmp(response, "LED ERROR busy\r\n"));
    CHECK(!opens && !jobs);
    timer = UINT32_MAX - 100;
    CHECK(!led_strip_start() && jobs == 1 && last_wait == 33);
    CHECK(led_strip_command("LED STATUS") && strstr(response, "mode=auto effect=fan bright=25"));
    CHECK(strstr(response, "top=3 cw=0"));
    CHECK(led_strip_command("LED TEST"));
    CHECK(!led_strip_wants_ambient());
    check_pattern(3, 2, 15);
    CHECK(led_strip_command("LED RING 0 CW"));
    check_pattern(0, 1, 4);
    CHECK(led_strip_command("LED BRIGHT 0") && last_wait == portMAX_DELAY);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(!pixels[i]); }
    CHECK(led_strip_command("LED BRIGHT 100") && pixels[0] == 0x008000);
    CHECK(led_strip_command("LED BRIGHT 101") && strstr(response, "BRIGHT <"));
    CHECK(led_strip_command("LED BRIGHT -1") && strstr(response, "BRIGHT <"));
    CHECK(led_strip_command("LED BRIGHT 1x") && strstr(response, "BRIGHT <"));
    CHECK(led_strip_command("LED BRIGHT 25"));
    check_pattern(0, 1, 4);
    CHECK(jobs == 6);
    ticks = UINT32_MAX - 10;
    rtc = UINT32_MAX - 100;
    CHECK(led_strip_command("LED RUN"));
    CHECK(!led_strip_wants_ambient());
    CHECK(pixels[0] == 0x200020 && pixels[1] == 0x100010 && pixels[15] == pixels[1]);
    ticks = 21;
    led_strip_service();
    CHECK(jobs == 7 && last_wait == 1);
    ticks = 22;
    rtc += 33000;
    led_strip_service();
    CHECK(jobs == 8 && pixels[0] > pixels[1] && pixels[1] > 0x100010 && pixels[15] < 0x100010);
    ticks = 60;
    rtc += 38000;
    led_strip_service();
    led_strip_service();
    CHECK(jobs == 9 && last_wait == 28);
    ticks = 9000;
    rtc += 8940123;
    led_strip_service();
    led_strip_service();
    CHECK(jobs == 10 && opens == 1 && last_wait == 33);
    CHECK(led_strip_command("LED STATUS") && strstr(response, "mode=run effect=chase"));
    CHECK(strstr(response, "max_gap_us=8940123"));
    CHECK(led_strip_command("LED OFF"));
    CHECK(!led_strip_wants_ambient());
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(!pixels[i]); }
    ticks = 9999;
    led_strip_service();
    CHECK(last_wait == portMAX_DELAY && jobs == 11);
    led_strip_fan(110);
    led_strip_ambient(0xff8040);
    CHECK(led_strip_inputs.duty_pct == 100 && jobs == 11);
    CHECK(led_strip_command("LED AUTO"));
    CHECK(led_strip_wants_ambient());
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(pixels[i] == 0x203f10); }
    CHECK(led_strip_command("LED STATUS") && strstr(response, "mode=auto effect=ambient"));
    CHECK(strstr(response, "max_gap_us=0"));
    led_strip_ota(LED_STRIP_OTA_PASSED, 1001);
    CHECK(led_strip_wants_ambient());
    led_strip_ota(LED_STRIP_OTA_IDLE, 0);
    CHECK(led_strip_inputs.permille == 1000);
    ticks += 33;
    led_strip_service();
    CHECK(led_strip_command("LED STATUS") && strstr(response, "effect=ota"));
    ticks += 3000;
    led_strip_service();
    CHECK(led_strip_command("LED STATUS") && strstr(response, "effect=fan"));
}

static void test_errors(void)
{
    unsigned before = jobs;
    fail = 2;
    CHECK(led_strip_command("LED RUN"));
    CHECK(!strcmp(response, "LED ERROR SPI0\r\n"));
    ticks += 100;
    led_strip_service();
    CHECK(jobs == before + 1 && !locked && last_wait == portMAX_DELAY);
    fail = 1;
    CHECK(led_strip_command("LED TEST") && !locked && jobs == before + 1);
    fail = 3;
    CHECK(led_strip_command("LED OFF") && !locked);
    fail = 4;
    CHECK(led_strip_command("LED TEST") && !locked);
    fail = 0;
    CHECK(led_strip_command("LED RUN"));
    fail = 2;
    ticks += 33;
    led_strip_service();
    CHECK(led_strip_command("LED STATUS"));
    CHECK(!strcmp(response, "LED running=0 frames=15 errors=5 max_transfer_us=1076 "
                            "mode=off effect=off bright=25 max_gap_us=0 top=0 cw=1\r\n"));
    stalled = true;
    CHECK(led_strip_command("LED RUN") && !strcmp(response, "LED ERROR busy\r\n"));
    CHECK(led_strip_wants_ambient());
    CHECK(led_strip_command("LED STATUS") && !strcmp(response, "LED ERROR busy\r\n"));
    led_strip_service(); /* Late SPI failure belongs to the timed-out RUN. */
    stalled = false;
    fail = 0;
    CHECK(led_strip_command("LED OFF") && !strcmp(response, "LED OK\r\n"));
    CHECK(!led_strip_wants_ambient());
    CHECK(!led_strip_replies->full && !led_strip_requests->full);
}

static void test_ring(void)
{
    unsigned before = jobs;
    CHECK(led_strip_command("LED RING 15 CW") && jobs == before); /* Still OFF. */
    CHECK(led_strip_command("LED TEST"));
    check_pattern(15, 0, 3);
    CHECK(led_strip_command("LED RING 2 CCW") && jobs == before + 2);
    check_pattern(2, 1, 14);
    CHECK(led_strip_command("LED RING 0 CCW"));
    check_pattern(0, 15, 12);
    CHECK(led_strip_command("LED RING 16 CW") && strstr(response, "RING <"));
    CHECK(led_strip_command("LED RING -1 CCW") && strstr(response, "RING <"));
    CHECK(led_strip_command("LED RING 5") && strstr(response, "RING <"));
    CHECK(led_strip_command("LED RING 5 CW!") && strstr(response, "RING <"));
    CHECK(led_strip_command("LED STATUS") && strstr(response, "top=0 cw=0"));
    CHECK(jobs == before + 3);
    CHECK(led_strip_command("LED RUN") && pixels[0] == 0x200020);
    ticks += 125;
    led_strip_service();
    CHECK(pixels[15] == 0x200020);
    CHECK(led_strip_command("LED RING 8 CW") && jobs == before + 5);
    ticks += 125;
    led_strip_service();
    CHECK(pixels[10] == 0x200020); /* Remapping did not reset the chase. */
    CHECK(led_strip_command("LED STATUS") && strstr(response, "top=8 cw=1"));
}

int main(void)
{
    test_effects();
    test_chase();
    test_commands();
    test_errors();
    test_ring();
    return 0;
}
