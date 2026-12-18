#include "led_fx.h"

void led_fx_ambient(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    (void)now_ms;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        rgb[i] = in->ambient_rgb;
    }
}
