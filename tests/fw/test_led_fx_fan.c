#include "led_fx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

/* One LED task timeline, with tick rollover during the first speed change. */
static led_fx_inputs_t inputs;
static uint32_t now_ms, rgb[LED_STRIP_COUNT];

static void frame(unsigned elapsed)
{
    now_ms += elapsed;
    led_fx_fan(&inputs, now_ms, rgb);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        CHECK(rgb[i] && rgb[i] <= 0xffffffu);
    }
}

static void change(unsigned duty)
{
    uint32_t before[LED_STRIP_COUNT];
    memcpy(before, rgb, sizeof(rgb));
    inputs.duty_pct = duty;
    frame(0);
    CHECK(!memcmp(before, rgb, sizeof(rgb)));
}

static void uniform(unsigned level)
{
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(rgb[i] == level * 0x101u); }
}

static void test_breath(void)
{
    now_ms = inputs.start_ms = UINT32_MAX - 4200u;
    led_fx_fan(&inputs, now_ms, rgb);
    CHECK(rgb[0] == 0x008080u);
    for (unsigned i = 1; i < LED_STRIP_COUNT; ++i) { CHECK(!rgb[i]); }
    frame(250);
    CHECK(rgb[1] < rgb[0]);
    frame(750);
    uniform(192);
    frame(1000);
    uniform(255);
    frame(1000);
    uniform(192);
    frame(1000);
    uniform(128);
    change(1);
    frame(250);
    CHECK(now_ms == 49u);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        CHECK(rgb[i] > 0x008080u && rgb[i] < 0x00c8c8u);
    }
    frame(250);
}

/* At least one channel reaches full intensity throughout the colour ramp. */
static unsigned level(unsigned i)
{
    unsigned r = rgb[i] >> 16, g = (rgb[i] >> 8) & 255u;
    return r > g ? r : g;
}

static unsigned crest(void)
{
    unsigned peak = 0, low = 255;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        unsigned v = level(i);
        if (v > level(peak)) { peak = i; }
        if (v < low) { low = v; }
    }
    CHECK(low >= 140 && low <= 155 && level(peak) >= 245);
    return peak;
}

static void test_wave(unsigned period_ms, unsigned color)
{
    uint32_t first[LED_STRIP_COUNT];
    memcpy(first, rgb, sizeof(rgb));
    unsigned prev = crest(), steps = 0;
    for (unsigned t = 0; t < period_ms;) {
        unsigned dt = period_ms - t;
        if (dt > LED_STRIP_PERIOD_MS) { dt = LED_STRIP_PERIOD_MS; }
        frame(dt);
        t += dt;
        for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
            for (unsigned shift = 0; shift <= 16; shift += 8) {
                unsigned channel = ((color >> shift) & 255u) * level(i) / 255u;
                CHECK(((rgb[i] >> shift) & 255u) == channel);
            }
        }
        unsigned next = crest();
        if (next != prev) {
            CHECK(next == (prev + 1u) % LED_STRIP_COUNT);
            ++steps;
            prev = next;
        }
    }
    CHECK(steps == LED_STRIP_COUNT);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        for (unsigned shift = 0; shift <= 16; shift += 8) {
            int a = (int)((first[i] >> shift) & 255u);
            int b = (int)((rgb[i] >> shift) & 255u);
            CHECK(abs(a - b) <= 2);
        }
    }
}

static void test_acceleration(void)
{
    unsigned start = crest();
    change(100);
    /* In the first quarter second the crest advances about 0.7 LEDs.
     * An abrupt change to full speed would already have advanced three. */
    for (unsigned i = 0; i < 10; ++i) { frame(25); }
    CHECK((crest() + LED_STRIP_COUNT - start) % LED_STRIP_COUNT <= 1u);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        CHECK((rgb[i] >> 16) >= level(i) - 4u && (rgb[i] & 255u) >= level(i) - 4u);
    }
    for (unsigned i = 0; i < 10; ++i) { frame(25); }
    unsigned distance = (crest() + LED_STRIP_COUNT - start) % LED_STRIP_COUNT;
    CHECK(distance == 3u || distance == 4u);
}

int main(void)
{
    test_breath();
    test_wave(3333, 0x00ffffu);
    test_acceleration();
    test_wave(500, 0xff6000u);
    change(UINT32_MAX);
    frame(1000000000u);
    test_wave(500, 0xff6000u);
    change(50);
    frame(500);
    test_wave(876, 0xffffffu);
    change(0);
    frame(250);
    CHECK((rgb[0] >> 16) > 0u && (rgb[0] >> 16) < level(0));
    change(100); /* Reverse a fade in flight. */
    frame(500);
    test_wave(500, 0xff6000u);
    change(0);
    frame(500);
    uniform(rgb[0] & 255u);
    return 0;
}
