#include "led_fx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static void check_strip(const led_fx_inputs_t *in, uint32_t elapsed, uint32_t color)
{
    uint32_t rgb[LED_STRIP_COUNT];
    memset(rgb, 0xff, sizeof(rgb));
    CHECK(led_fx_render(in, in->phase_ms + elapsed, LED_STRIP_AUTO, 100, rgb) == LED_FX_OTA);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { CHECK(rgb[i] == color); }
}

static void test_fill(led_strip_ota_phase_t phase, uint32_t channel)
{
    led_fx_inputs_t in = {.phase = phase, .start_ms = UINT32_MAX - 499u};
    uint32_t rgb[LED_STRIP_COUNT], full[LED_STRIP_COUNT];
    in.permille = 1000;
    led_fx_ota(&in, in.start_ms, full);
    CHECK(full[0] == 255u * channel && full[0] > full[1] && full[1] > full[2]);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        CHECK(full[i] > 0 && full[i] <= 255u * channel && full[i] % channel == 0);
    }

    /* At each progress value the glow wraps within the covered arc.
     * Check the fractional leading LED against its unscaled level. */
    for (in.permille = 0; in.permille <= 1000; ++in.permille) {
        led_fx_ota(&in, in.start_ms, rgb);
        for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
            unsigned fill = in.permille * LED_STRIP_COUNT;
            if (fill <= i * 1000u) { CHECK(rgb[i] == 0); }
            else if (fill >= (i + 1u) * 1000u) {
                CHECK(rgb[i] >= 155u * channel && rgb[i] <= 255u * channel && rgb[i] % channel == 0);
            }
            else {
                /* Compare with a fully covered LED the same distance
                 * from the head. A full ring advances 8 milli-LEDs/ms. */
                CHECK(rgb[i] % channel == 0);
                unsigned distance = i ? fill % 1000u : 0u;
                led_fx_inputs_t reference = in;
                reference.permille = 1000;
                uint32_t covered[LED_STRIP_COUNT];
                led_fx_ota(&reference, in.start_ms + distance / 8u, covered);
                unsigned scaled = (covered[0] / channel) * (fill % 1000u);
                unsigned actual = (rgb[i] / channel) * 1000u;
                CHECK(actual <= scaled + 500u && scaled <= actual + 500u);
            }
        }
    }
    in.permille = UINT32_MAX;
    led_fx_ota(&in, in.start_ms, rgb);
    CHECK(!memcmp(rgb, full, sizeof(rgb)));
    CHECK(full[15] == full[1]);

    in.permille = 375;
    led_fx_ota(&in, in.start_ms, rgb);
    CHECK(rgb[5] == full[1] && !rgb[6]);
    in.permille = 400; /* 6.4 LEDs, head well away from the fractional edge. */
    led_fx_ota(&in, in.start_ms + 1000u, rgb);
    CHECK(rgb[0] == 155u * channel && rgb[5] >= rgb[0]);
    CHECK(rgb[6] == 62u * channel && !rgb[7]);

    in.permille = 500;
    in.phase_ms = in.start_ms + 500u;
    led_fx_ota(&in, in.phase_ms, rgb);
    CHECK(rgb[2] == full[0] && rgb[1] == rgb[3] && rgb[0] < rgb[1]);
    for (unsigned i = 8; i < LED_STRIP_COUNT; ++i) { CHECK(!rgb[i]); }
    led_fx_ota(&in, in.start_ms + 1000u, rgb);
    CHECK(rgb[4] == full[0] && rgb[3] > rgb[0] && !rgb[8]);
    led_fx_ota(&in, in.start_ms + 1500u, rgb);
    CHECK(rgb[6] == full[0] && rgb[7] == rgb[5] && !rgb[8]);
    CHECK(led_fx_render(&in, in.start_ms + 2000u, LED_STRIP_AUTO, 25, rgb) == LED_FX_OTA);
    CHECK(rgb[0] == 63u * channel);
}

static void test_erase(void)
{
    led_fx_inputs_t in = {.phase = LED_STRIP_OTA_ERASING, .phase_ms = UINT32_MAX - 250u};
    check_strip(&in, 0, 0x371400);
    check_strip(&in, 250, 0x9b3a00);
    check_strip(&in, 500, 0xff5f00);
    in.permille = 1000;
    check_strip(&in, 750, 0x9b3a00);
    check_strip(&in, 1000, 0x371400);
    check_strip(&in, 4500, 0xff5f00);
}

static void test_results(void)
{
    led_fx_inputs_t in = {.phase = LED_STRIP_OTA_PASSED, .phase_ms = UINT32_MAX - 499u};
    uint32_t rgb[LED_STRIP_COUNT];
    check_strip(&in, 0, 0x009b00);
    check_strip(&in, 250, 0x00cd00);
    check_strip(&in, 500, 0x00ff00);
    check_strip(&in, 750, 0x00cd00);
    for (unsigned ms = 1000; ms < 3000; ++ms) { check_strip(&in, ms, 0x009b00); }
    CHECK(led_fx_render(&in, in.phase_ms + 3000u, LED_STRIP_AUTO, 100, rgb) == LED_FX_FAN);

    in.phase = LED_STRIP_OTA_FAILED;
    for (unsigned flash = 0; flash < 3; ++flash) {
        unsigned start = flash * 400u;
        check_strip(&in, start, 0xff0000);
        check_strip(&in, start + 199u, 0xff0000);
        check_strip(&in, start + 200u, 0);
        check_strip(&in, start + 399u, 0);
    }
    for (unsigned ms = 1200; ms < 3000; ++ms) { check_strip(&in, ms, 0xff0000); }
    in.have_ambient = true;
    in.ambient_ms = in.phase_ms + 2999u;
    check_strip(&in, 2999, 0xff0000);
    CHECK(led_fx_render(&in, in.ambient_ms + 1u, LED_STRIP_AUTO, 100, rgb) == LED_FX_AMBIENT);
    in.phase = LED_STRIP_OTA_IDLE;
    CHECK(led_fx_render(&in, in.ambient_ms, LED_STRIP_AUTO, 100, rgb) == LED_FX_AMBIENT);
}

int main(void)
{
    test_fill(LED_STRIP_OTA_VERIFYING, 0x000001u);
    test_fill(LED_STRIP_OTA_WRITING, 0x000100u);
    test_erase();
    test_results();
    return 0;
}
