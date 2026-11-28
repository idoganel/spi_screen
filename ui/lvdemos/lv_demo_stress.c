/* Adapted from LVGL demos/stress/lv_demo_stress.c.
 * Copyright (c) 2025 LVGL Kft
 * SPDX-License-Identifier: MIT
 */
#include "ui_lvdemos.h"

static void lv_demo_stress_width(void *object, int32_t width)
{
    lv_obj_set_width(object, width);
}

static void lv_demo_stress_value(void *object, int32_t value)
{
    lv_bar_set_value(object, value, LV_ANIM_OFF);
}

static void lv_demo_stress_step(lv_timer_t *timer)
{
    lv_obj_t *grid = lv_timer_get_user_data(timer);
    /* Bound the number of live objects, while deletion interrupts running animations. */
    if (lv_obj_get_child_count(grid) == 9) { lv_obj_delete(lv_obj_get_child(grid, 0)); }
    static const uint32_t palette[] = {0x3063a5, 0x25796e, 0x974f63, 0x896338};
    lv_obj_t *card = ui_lvdemos_box(grid, 0, 0, 66, 55, palette[lv_rand(0, 3)], 7);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_obj_t *widget;
    if (lv_rand(0, 1) == 0) {
        widget = lv_bar_create(card);
        lv_obj_set_style_bg_color(widget, lv_color_white(), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(widget, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_size(widget, 46, 6);
        lv_obj_center(widget);
        lv_anim_set_exec_cb(&animation, lv_demo_stress_value);
        lv_anim_set_values(&animation, 5, 100);
    } else {
        widget = lv_button_create(card);
        lv_obj_set_style_bg_color(widget, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(widget, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(widget, 4, 0);
        lv_obj_set_height(widget, 25);
        lv_obj_center(widget);
        lv_obj_t *mark = lv_label_create(widget);
        lv_label_set_text_static(mark, LV_SYMBOL_OK);
        lv_obj_set_style_text_color(mark, lv_color_hex(0x101922), 0);
        lv_obj_center(mark);
        lv_anim_set_exec_cb(&animation, lv_demo_stress_width);
        lv_anim_set_values(&animation, 22, 52);
    }
    lv_anim_set_var(&animation, widget);
    lv_anim_set_duration(&animation, 460);
    lv_anim_set_reverse_duration(&animation, 460);
    lv_anim_set_repeat_count(&animation, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&animation);
}

void ui_lvdemos_stress(lv_obj_t *root)
{
    ui_lvdemos_label(root, "Widget stress", 12, 10, &lv_font_montserrat_20, 0x9aeed9);
    lv_obj_t *grid = ui_lvdemos_box(root, 12, 44, 216, 186, 0x101922, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(grid, 9, 0);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_timer_t *timer = ui_lvdemos_timer(grid, lv_demo_stress_step, 180);
    lv_timer_ready(timer);
}
