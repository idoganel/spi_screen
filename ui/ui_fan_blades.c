#include "ui_fan_blades.h"

void ui_fan_draw_blades(lv_layer_t *layer, int32_t x, int32_t y, uint16_t phase, lv_color_t color)
{
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = color;
    line.width = 7;
    line.round_start = 1;
    line.round_end = 1;
    for(int32_t blade = 0; blade < 3; ++blade) {
        int16_t angle = (int16_t)(((int32_t)phase + blade * 120) % 360);
        line.p1.x = x;
        line.p1.y = y;
        line.p2.x = x + (lv_trigo_cos(angle) * 13) / 32768;
        line.p2.y = y + (lv_trigo_sin(angle) * 13) / 32768;
        lv_draw_line(layer, &line);
    }
}
