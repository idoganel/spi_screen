#ifndef LED_FX_H
#define LED_FX_H

#include "led_strip.h"
#include <stdbool.h>

#define LED_STRIP_COUNT 6u
#define LED_STRIP_PERIOD_MS 33u
#define LED_FX_RESULT_MS 3000u
#define LED_FX_AMBIENT_MS 250u

typedef struct {
    led_strip_ota_phase_t phase;
    unsigned permille;
    uint32_t phase_ms;
    unsigned duty_pct;
    bool have_ambient;
    bool ambient_columns;
    bool ambient_blend;
    union {
        uint32_t ambient_rgb; /* Uniform input when ambient_columns is false. */
        uint32_t ambient_colors[LED_STRIP_COUNT];
    };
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

/* Effects fill all six 0xRRGGBB pixels at full brightness. */
void led_fx_chase(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
void led_fx_fan(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
void led_fx_ota(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
void led_fx_ambient(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb);
led_fx_t led_fx_render(const led_fx_inputs_t *in, uint32_t now_ms, led_strip_mode_t mode,
                       unsigned brightness, uint32_t *rgb);

#endif
