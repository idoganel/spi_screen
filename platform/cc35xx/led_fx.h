#ifndef LED_FX_H
#define LED_FX_H

#include "led_strip.h"
#include <stdbool.h>

#define LED_STRIP_PERIOD_MS 33u
#define LED_FX_RESULT_MS 3000u
#define LED_FX_AMBIENT_MS 250u

typedef struct {
    led_strip_ota_phase_t phase;
    unsigned permille;
    uint32_t phase_ms;
    unsigned duty_pct;
    bool have_ambient;
    bool ambient_blend;
    uint32_t ambient_colors[LED_STRIP_COUNT];
    uint32_t ambient_from[LED_STRIP_COUNT];
    uint32_t ambient_changed_ms;
    uint32_t ambient_ms;
    uint32_t start_ms;
} led_fx_inputs_t;

typedef enum {
    LED_FX_FAN, LED_FX_AMBIENT, LED_FX_OTA, LED_FX_CHASE, LED_FX_TEST, LED_FX_OFF
} led_fx_t;

typedef enum {
    LED_STRIP_AUTO, LED_STRIP_RUN, LED_STRIP_TEST, LED_STRIP_OFF
} led_strip_mode_t;

/* Smoothstep for weights in thousandths, flat at both ends. */
static inline unsigned led_fx_smooth(unsigned x)
{
    return x * x * (3000u - 2u * x) / 1000000u;
}

/* Circular distance in thousandths of an LED, with a two-LED falloff. */
static inline unsigned led_fx_glow(unsigned pos, unsigned head, unsigned length)
{
    unsigned distance = pos > head ? pos - head : head - pos;
    if (length - distance < distance) { distance = length - distance; }
    return distance < 2000u ? led_fx_smooth(1000u - distance / 2u) : 0u;
}

/* Effects fill the ring in clockwise order with full-brightness 0xRRGGBB. */
void led_fx_chase(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
void led_fx_fan(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
void led_fx_ota(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
void led_fx_ambient(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
led_fx_t led_fx_render(const led_fx_inputs_t *in, uint32_t now_ms, led_strip_mode_t mode,
                       unsigned brightness, uint32_t *rgb);

#endif
