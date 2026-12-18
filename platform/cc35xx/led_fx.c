#include "led_fx.h"
#include <string.h>

void led_fx_chase(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    /* Eight steps per pixel. At 25% this reproduces the bench's 32..0 fade. */
    unsigned step = (now_ms - in->start_ms) / LED_STRIP_PERIOD_MS;
    unsigned pixel = (step / 8u) % LED_STRIP_COUNT;
    unsigned level = (step % 8u) * 16u;
    memset(rgb, 0, LED_STRIP_COUNT * sizeof(*rgb));
    rgb[pixel] = (128u - level) * 0x000101u;
    rgb[(pixel + 1u) % LED_STRIP_COUNT] = level * 0x000101u;
}

static led_fx_t led_fx_select(const led_fx_inputs_t *in, uint32_t now_ms, led_strip_mode_t mode)
{
    if (mode == LED_STRIP_OFF) { return LED_FX_OFF; }
    if (mode == LED_STRIP_TEST) { return LED_FX_TEST; }
    if (mode == LED_STRIP_RUN) { return LED_FX_CHASE; }
    bool result = in->phase == LED_STRIP_OTA_PASSED || in->phase == LED_STRIP_OTA_FAILED;
    if (in->phase != LED_STRIP_OTA_IDLE && (!result || now_ms - in->phase_ms < LED_FX_RESULT_MS)) {
        return LED_FX_OTA;
    }
    if (in->have_ambient && now_ms - in->ambient_ms < LED_FX_AMBIENT_MS) {
        return LED_FX_AMBIENT;
    }
    return LED_FX_FAN;
}

led_fx_t led_fx_render(const led_fx_inputs_t *in, uint32_t now_ms, led_strip_mode_t mode,
                       unsigned brightness, uint32_t *rgb)
{
    static const uint32_t colors[LED_STRIP_COUNT] = {
        0x800000, 0x008000, 0x000080, 0x808000, 0x008080, 0x800080
    };
    led_fx_t effect = led_fx_select(in, now_ms, mode);
    switch (effect) {
    case LED_FX_FAN: led_fx_fan(in, now_ms, rgb); break;
    case LED_FX_AMBIENT: led_fx_ambient(in, now_ms, rgb); break;
    case LED_FX_OTA: led_fx_ota(in, now_ms, rgb); break;
    case LED_FX_CHASE: led_fx_chase(in, now_ms, rgb); break;
    case LED_FX_TEST: memcpy(rgb, colors, sizeof(colors)); break;
    case LED_FX_OFF: memset(rgb, 0, sizeof(colors)); break;
    }
    if (brightness > 100u) { brightness = 100u; }
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        uint32_t r = ((rgb[i] >> 16) & 255u) * brightness / 100u;
        uint32_t g = ((rgb[i] >> 8) & 255u) * brightness / 100u;
        uint32_t b = (rgb[i] & 255u) * brightness / 100u;
        rgb[i] = (r << 16) | (g << 8) | b;
    }
    return effect;
}
