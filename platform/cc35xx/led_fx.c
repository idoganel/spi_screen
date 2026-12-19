#include "led_fx.h"
#include <string.h>

void led_fx_chase(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    unsigned length = LED_STRIP_COUNT * 1000u;
    unsigned head = ((now_ms - in->start_ms) % 2000u) * length / 2000u;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        unsigned level = 128u * led_fx_glow(i * 1000u, head, length) / 1000u;
        rgb[i] = level * 0x000101u;
    }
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
    led_fx_t effect = led_fx_select(in, now_ms, mode);
    switch (effect) {
    case LED_FX_FAN: led_fx_fan(in, now_ms, rgb); break;
    case LED_FX_AMBIENT: led_fx_ambient(in, now_ms, rgb); break;
    case LED_FX_OTA: led_fx_ota(in, now_ms, rgb); break;
    case LED_FX_CHASE: led_fx_chase(in, now_ms, rgb); break;
    case LED_FX_TEST:
        for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { rgb[i] = 0x101010u; }
        rgb[0] = 0x800000u;
        rgb[1] = 0x008000u;
        rgb[LED_STRIP_COUNT / 4u] = 0x000080u;
        break;
    case LED_FX_OFF: memset(rgb, 0, LED_STRIP_COUNT * sizeof(*rgb)); break;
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
