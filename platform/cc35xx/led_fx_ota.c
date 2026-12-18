#include "led_fx.h"

void led_fx_ota(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    led_fx_chase(in, now_ms, rgb);
}
