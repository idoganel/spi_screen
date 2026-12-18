#include "led_fx.h"

static unsigned led_fx_ota_pulse(uint32_t ms)
{
    /* Smoothstep on each half of a second, with flat ends at 0 and 1000. */
    unsigned t = ms < 500u ? ms : 1000u - ms;
    return t * t * (1500u - 2u * t) / 125000u;
}

static void led_fx_ota_fill(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    unsigned filled = LED_STRIP_COUNT * (in->permille < 1000u ? in->permille : 1000u);
    /* Progress reports reset phase_ms. Use the mode clock so the highlight
     * keeps travelling between reports. Distances are thousandths of an LED. */
    unsigned sweep = (now_ms - in->start_ms) % 2000u;
    if (sweep > 1000u) { sweep = 2000u - sweep; }
    unsigned head = filled > 1000u ? (filled - 1000u) * sweep / 1000u : 0;
    uint32_t channel = in->phase == LED_STRIP_OTA_WRITING ? 0x000100u : 0x000001u;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        unsigned pos = i * 1000u;
        unsigned distance = pos > head ? pos - head : head - pos;
        unsigned level = 105u + (distance < 1500u ? (1500u - distance) / 10u : 0u);
        unsigned coverage = filled > pos ? filled - pos : 0;
        if (coverage < 1000u) { level = (level * coverage + 500u) / 1000u; }
        rgb[i] = level * channel;
    }
}

void led_fx_ota(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    uint32_t elapsed = now_ms - in->phase_ms;
    uint32_t color = 0;
    switch (in->phase) {
    case LED_STRIP_OTA_VERIFYING:
    case LED_STRIP_OTA_WRITING:
        led_fx_ota_fill(in, now_ms, rgb);
        return;
    case LED_STRIP_OTA_ERASING: {
        unsigned level = 55u + led_fx_ota_pulse(elapsed % 1000u) / 5u;
        color = (level << 16) | ((level * 3u / 8u) << 8);
        break;
    }
    case LED_STRIP_OTA_PASSED:
        color = (155u + (elapsed < 1000u ? led_fx_ota_pulse(elapsed) / 10u : 0u)) << 8;
        break;
    case LED_STRIP_OTA_FAILED:
        if (elapsed >= 1200u || elapsed % 400u < 200u) { color = 0xff0000u; }
        break;
    case LED_STRIP_OTA_IDLE:
        break;
    }
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { rgb[i] = color; }
}
