#include "led_fx.h"

#define LED_FX_FADE_MS 100u

static uint32_t led_fx_ambient_color(uint32_t color)
{
    int r = (color >> 16) & 255, g = (color >> 8) & 255, b = color & 255;
    int high = r > g ? r : g;
    int low = r < g ? r : g;
    if (b > high) { high = b; }
    if (b < low) { low = b; }
    /* Suppress near-black RGB565 quantization noise before boosting chroma. */
    if (high < 16) { return 0; }

    /* Expand the channel range by 1/8 about its midpoint. Limit the
     * expansion equally at both ends to preserve hue without clipping. */
    int range = high - low;
    int boost = (range + 8) / 16;
    if (boost > low) { boost = low; }
    if (boost > 255 - high) { boost = 255 - high; }
    if (!boost) { return color; }
    r += (2 * r - high - low) * boost / range;
    g += (2 * g - high - low) * boost / range;
    b += (2 * b - high - low) * boost / range;
    return (uint32_t)((r << 16) | (g << 8) | b);
}

void led_fx_ambient(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    uint32_t age = now_ms - in->ambient_changed_ms;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        uint32_t target = led_fx_ambient_color(in->ambient_columns ? in->ambient_colors[i] : in->ambient_rgb);
        if (!in->ambient_blend || age >= LED_FX_FADE_MS) {
            rgb[i] = target;
            continue;
        }
        uint32_t result = 0;
        for (unsigned shift = 0; shift <= 16; shift += 8) {
            uint32_t a = (in->ambient_from[i] >> shift) & 255u;
            uint32_t b = (target >> shift) & 255u;
            result |= ((a * (LED_FX_FADE_MS - age) + b * age + LED_FX_FADE_MS / 2) / LED_FX_FADE_MS) << shift;
        }
        rgb[i] = result;
    }
}
