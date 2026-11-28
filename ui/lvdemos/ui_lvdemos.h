#ifndef UI_LVDEMOS_H
#define UI_LVDEMOS_H

#include "lvgl.h"

#define UI_LVDEMOS_NAMES "widgets,benchmark,music,stress"
#define UI_LVDEMOS_CHOICES "widgets|benchmark|music|stress"

typedef enum {
    UI_LVDEMOS_NONE,
    UI_LVDEMOS_WIDGETS,
    UI_LVDEMOS_BENCHMARK,
    UI_LVDEMOS_MUSIC,
    UI_LVDEMOS_STRESS
} ui_lvdemos_scene_t;

ui_lvdemos_scene_t ui_lvdemos_parse(const char *name);
const char *ui_lvdemos_name(ui_lvdemos_scene_t scene);
void ui_lvdemos_create(lv_display_t *display, ui_lvdemos_scene_t scene);

void ui_lvdemos_widgets(lv_obj_t *root);
void ui_lvdemos_benchmark(lv_obj_t *root);
void ui_lvdemos_music(lv_obj_t *root);
void ui_lvdemos_stress(lv_obj_t *root);
void ui_lvdemos_benchmark_result(char *out, size_t capacity);

lv_obj_t *ui_lvdemos_box(lv_obj_t *parent, int32_t x, int32_t y, int32_t width, int32_t height,
                        uint32_t color, int32_t radius);
lv_obj_t *ui_lvdemos_label(lv_obj_t *parent, const char *text, int32_t x, int32_t y,
                          const lv_font_t *font, uint32_t color);
lv_timer_t *ui_lvdemos_timer(lv_obj_t *owner, lv_timer_cb_t callback, uint32_t period);

#endif
