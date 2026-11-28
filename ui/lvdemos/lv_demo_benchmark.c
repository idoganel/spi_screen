/* Adapted from LVGL demos/benchmark/lv_demo_benchmark.c.
 * Copyright (c) 2025 LVGL Kft
 * SPDX-License-Identifier: MIT
 */
#include "ui_lvdemos.h"
#include <stdio.h>
#include <string.h>

#define LV_DEMO_BENCHMARK_PERIOD 3500U

static void lv_demo_benchmark_color(void *object, int32_t hue)
{
    lv_obj_set_style_bg_color(object, lv_color_hsv_to_rgb((uint16_t)hue, 66, 90), 0);
}

static void lv_demo_benchmark_text_color(void *object, int32_t hue)
{
    lv_obj_set_style_text_color(object, lv_color_hsv_to_rgb((uint16_t)hue, 55, 100), 0);
}

static void lv_demo_benchmark_arc_angle(void *object, int32_t angle)
{
    lv_arc_set_rotation(object, angle);
}

static void lv_demo_benchmark_scroll(void *object, int32_t offset)
{
    lv_obj_scroll_to_y(object, offset, LV_ANIM_OFF);
}

static void lv_demo_benchmark_anim(lv_obj_t *object, lv_anim_exec_xcb_t update, int32_t end,
                                   uint32_t duration, uint32_t delay)
{
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, object);
    lv_anim_set_exec_cb(&animation, update);
    lv_anim_set_values(&animation, 0, end);
    lv_anim_set_duration(&animation, duration);
    lv_anim_set_delay(&animation, delay);
    lv_anim_set_reverse_duration(&animation, duration);
    lv_anim_set_repeat_count(&animation, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&animation);
}

static void lv_demo_benchmark_single_rectangle(lv_obj_t *panel)
{
    lv_obj_t *rect = ui_lvdemos_box(panel, 70, 52, 100, 100, 0, 0);
    lv_demo_benchmark_anim(rect, lv_demo_benchmark_color, 359, 1550, 0);
}

static void lv_demo_benchmark_multiple_rectangles(lv_obj_t *panel)
{
    for (int32_t i = 0; i < 9; ++i) {
        lv_obj_t *rect = ui_lvdemos_box(panel, 24 + i % 3 * 66, 15 + i / 3 * 62, 58, 55, 0, 9);
        lv_demo_benchmark_anim(rect, lv_demo_benchmark_color, 359, 1250, (uint32_t)i * 90);
    }
}

static void lv_demo_benchmark_multiple_labels(lv_obj_t *panel)
{
    for (int32_t i = 0; i < 10; ++i) {
        lv_obj_t *label = ui_lvdemos_label(panel, "Hello LVGL!", 16 + i % 2 * 114, 18 + i / 2 * 36,
                                         &lv_font_montserrat_14, 0xffffff);
        lv_demo_benchmark_anim(label, lv_demo_benchmark_text_color, 359, 900, (uint32_t)i * 80);
    }
}

static void lv_demo_benchmark_multiple_arcs(lv_obj_t *panel)
{
    for (int32_t i = 0; i < 4; ++i) {
        lv_obj_t *arc = lv_arc_create(panel);
        lv_obj_remove_style_all(arc);
        lv_obj_set_size(arc, 76, 76);
        lv_obj_set_pos(arc, 33 + i % 2 * 100, 14 + i / 2 * 94);
        lv_arc_set_bg_angles(arc, 0, 360);
        lv_arc_set_angles(arc, 0, 100 + i * 38);
        lv_obj_set_style_arc_color(arc, lv_color_hex(0x223746), LV_PART_MAIN);
        lv_obj_set_style_arc_width(arc, 8, LV_PART_MAIN);
        lv_obj_set_style_arc_color(arc, lv_color_hsv_to_rgb((uint16_t)(167 + i * 22), 63, 91),
                                   LV_PART_INDICATOR);
        lv_obj_set_style_arc_width(arc, 8, LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
        lv_obj_set_style_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
        lv_demo_benchmark_anim(arc, lv_demo_benchmark_arc_angle, 360, 1300, (uint32_t)i * 80);
    }
}

static void lv_demo_benchmark_scrolling(lv_obj_t *panel)
{
    lv_obj_set_scrollable(panel, true);
    lv_obj_set_scroll_dir(panel, LV_DIR_VER);
    for (int32_t i = 0; i < 6; ++i) {
        lv_obj_t *card = ui_lvdemos_box(panel, 12, 7 + i * 56, 216, 48, 0x253847, 8);
        lv_obj_t *label = ui_lvdemos_label(card, "", 14, 14, &lv_font_montserrat_14, 0xf3f7fa);
        lv_label_set_text_fmt(label, "LVGL container %d", (int)(i + 1));
    }
    lv_obj_update_layout(panel);
    lv_demo_benchmark_anim(panel, lv_demo_benchmark_scroll, lv_obj_get_scroll_bottom(panel), 1400, 0);
}

static const struct {
    const char *title;
    const char *key;
    void (*create)(lv_obj_t *);
} lv_demo_benchmark_scenes[] = {
    {"Single rectangle", "rectangle", lv_demo_benchmark_single_rectangle},
    {"Multiple rectangles", "rectangles", lv_demo_benchmark_multiple_rectangles},
    {"Multiple labels", "labels", lv_demo_benchmark_multiple_labels},
    {"Multiple arcs", "arcs", lv_demo_benchmark_multiple_arcs},
    {"Scrolling containers", "scroll", lv_demo_benchmark_scrolling},
};

typedef struct {
    uint32_t frames;
    uint32_t elapsed;
} lv_demo_benchmark_sample_t;

static lv_demo_benchmark_sample_t lv_demo_benchmark_samples[sizeof(lv_demo_benchmark_scenes) /
                                                            sizeof(lv_demo_benchmark_scenes[0])];
static unsigned lv_demo_benchmark_scene;
static uint32_t lv_demo_benchmark_start, lv_demo_benchmark_frames, lv_demo_benchmark_loops;

static void lv_demo_benchmark_load(lv_obj_t *root)
{
    lv_label_set_text_static(lv_obj_get_child(root, 0), lv_demo_benchmark_scenes[lv_demo_benchmark_scene].title);
    lv_obj_t *old_panel = lv_obj_get_child(root, 1);
    if (old_panel) { lv_obj_delete(old_panel); }
    lv_obj_t *panel = ui_lvdemos_box(root, 0, 37, 240, 203, 0x101922, 0);
    lv_demo_benchmark_scenes[lv_demo_benchmark_scene].create(panel);
    lv_demo_benchmark_frames = 0;
    lv_demo_benchmark_start = lv_tick_get();
}

static void lv_demo_benchmark_next_scene(lv_timer_t *timer)
{
    lv_demo_benchmark_samples[lv_demo_benchmark_scene] = (lv_demo_benchmark_sample_t){
        lv_demo_benchmark_frames, lv_tick_elaps(lv_demo_benchmark_start)
    };
    if (++lv_demo_benchmark_scene == sizeof(lv_demo_benchmark_scenes) / sizeof(lv_demo_benchmark_scenes[0])) {
        lv_demo_benchmark_scene = 0;
        ++lv_demo_benchmark_loops;
    }
    lv_demo_benchmark_load(lv_timer_get_user_data(timer));
}

static void lv_demo_benchmark_rendered(lv_event_t *event)
{
    (void)event;
    ++lv_demo_benchmark_frames;
}

static void lv_demo_benchmark_delete(lv_event_t *event)
{
    lv_obj_t *root = lv_event_get_target(event);
    lv_display_remove_event_cb_with_user_data(lv_event_get_user_data(event), lv_demo_benchmark_rendered, root);
}

void ui_lvdemos_benchmark(lv_obj_t *root)
{
    lv_demo_benchmark_scene = 0;
    lv_demo_benchmark_loops = 0;
    memset(lv_demo_benchmark_samples, 0, sizeof(lv_demo_benchmark_samples));
    ui_lvdemos_label(root, "", 12, 9, &lv_font_montserrat_20, 0x9aeed9);
    lv_demo_benchmark_load(root);
    lv_display_t *display = lv_obj_get_display(root);
    lv_display_add_event_cb(display, lv_demo_benchmark_rendered, LV_EVENT_RENDER_READY, root);
    lv_obj_add_event_cb(root, lv_demo_benchmark_delete, LV_EVENT_DELETE, display);
    ui_lvdemos_timer(root, lv_demo_benchmark_next_scene, LV_DEMO_BENCHMARK_PERIOD);
}

void ui_lvdemos_benchmark_result(char *out, size_t capacity)
{
    int wrote = snprintf(out, capacity, "LV DEMO RESULT loops=%lu scene=%s fps",
                         (unsigned long)lv_demo_benchmark_loops,
                         lv_demo_benchmark_scenes[lv_demo_benchmark_scene].key);
    for (unsigned i = 0; i < sizeof(lv_demo_benchmark_samples) / sizeof(lv_demo_benchmark_samples[0]); ++i) {
        if (wrote < 0 || (size_t)wrote >= capacity) { return; }
        out += wrote;
        capacity -= (size_t)wrote;
        lv_demo_benchmark_sample_t sample = lv_demo_benchmark_samples[i];
        if (!sample.elapsed) {
            wrote = snprintf(out, capacity, " %s=pending", lv_demo_benchmark_scenes[i].key);
        } else {
            uint32_t milli_fps = sample.frames * 1000000U / sample.elapsed;
            wrote = snprintf(out, capacity, " %s=%lu.%03lu", lv_demo_benchmark_scenes[i].key,
                             (unsigned long)(milli_fps / 1000), (unsigned long)(milli_fps % 1000));
        }
    }
    if (wrote >= 0 && (size_t)wrote < capacity) {
        snprintf(out + wrote, capacity - (size_t)wrote, "\r\n");
    }
}
