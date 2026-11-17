#ifndef UI_FAN_BLADES_H
#define UI_FAN_BLADES_H
#include "lvgl.h"
/* Kept as the source of the generated alpha atlas, not used per frame. */
void ui_fan_draw_blades(lv_layer_t *layer, int32_t x, int32_t y, uint16_t phase, lv_color_t color);
#endif
