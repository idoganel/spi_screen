/* Adapted from LVGL demos/music/lv_demo_music_main.c and assets/spectrum_1.h.
 * Copyright (c) 2025 LVGL Kft
 * SPDX-License-Identifier: MIT
 */
#include "ui_lvdemos.h"
#include "spectrum_1.h"

#define LV_DEMO_MUSIC_BARS 32
#define LV_DEMO_MUSIC_FRAME_MS 33U

static uint32_t lv_demo_music_start, lv_demo_music_sample;

static int32_t lv_demo_music_sin(int32_t angle, int32_t radius)
{
    return lv_trigo_sin((int16_t)(angle % 360)) * radius / LV_TRIGO_SIN_MAX;
}

static void lv_demo_music_draw(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    uint32_t frame = lv_demo_music_sample;
    const uint8_t *sample = lv_demo_music_spectrum[frame % LV_DEMO_MUSIC_SAMPLES];
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    int32_t x = area.x1 + lv_area_get_width(&area) / 2;
    int32_t y = area.y1 + lv_area_get_height(&area) / 2;

    /* The upstream radial spectrum tapers each of four bands across neighboring bars. */
    static const int32_t band_width[] = {12, 8, 6, 4};
    int32_t radius[LV_DEMO_MUSIC_BARS] = {0};
    for (int32_t band = 0; band < 4; ++band) {
        for (int32_t i = 0; i < band_width[band]; ++i) {
            int32_t angle = i * 360 / band_width[band] - 90;
            int32_t weight = lv_demo_music_sin(angle, 180) + 180;
            int32_t index = band * 8 - band_width[band] / 2 + i + LV_DEMO_MUSIC_BARS;
            radius[index % LV_DEMO_MUSIC_BARS] += (sample[band] * weight) >> 10;
        }
    }

    lv_draw_triangle_dsc_t triangle;
    lv_draw_triangle_dsc_init(&triangle);
    triangle.opa = LV_OPA_COVER;
    for (int32_t i = 0; i < LV_DEMO_MUSIC_BARS; ++i) {
        /* Fill the 240x240 panel: a 58 px ring plus up to 44 px of spectrum. */
        int32_t magnitude = radius[i] * 3 > 44 ? 44 : radius[i] * 3;
        int32_t outer = 58 + magnitude;
        int32_t angle = (i * 360 / LV_DEMO_MUSIC_BARS + (int32_t)(frame % 360)) % 360;
        triangle.color = lv_color_mix(lv_color_hex(0xf595c4), lv_color_hex(0x6379dd),
                                      (uint8_t)(magnitude * 255 / 44));
        triangle.p[0] = (lv_point_precise_t){x, y};
        triangle.p[1] = (lv_point_precise_t){x + lv_demo_music_sin(angle + 90, outer),
                                           y + lv_demo_music_sin(angle, outer)};
        triangle.p[2] = (lv_point_precise_t){x + lv_demo_music_sin(angle + 97, outer),
                                           y + lv_demo_music_sin(angle + 7, outer)};
        lv_draw_triangle(layer, &triangle);
    }
}

static void lv_demo_music_frame(lv_timer_t *timer)
{
    /* The board can spend several ticks flushing bands from one refresh. */
    lv_demo_music_sample = lv_tick_elaps(lv_demo_music_start) / LV_DEMO_MUSIC_FRAME_MS;
    lv_obj_invalidate(lv_timer_get_user_data(timer));
}

void ui_lvdemos_music(lv_obj_t *root)
{
    ui_lvdemos_label(root, "Music visualizer", 12, 9, &lv_font_montserrat_20, 0x9aeed9);
    lv_obj_t *spectrum = ui_lvdemos_box(root, 0, 26, 240, 214, 0x101922, 0);
    lv_demo_music_start = lv_tick_get();
    lv_demo_music_sample = 0;
    lv_obj_add_event_cb(spectrum, lv_demo_music_draw, LV_EVENT_DRAW_MAIN, NULL);
    ui_lvdemos_box(spectrum, 76, 63, 88, 88, 0x182632, LV_RADIUS_CIRCLE);
    ui_lvdemos_label(spectrum, LV_SYMBOL_AUDIO, 110, 96, &lv_font_montserrat_20, 0xffb4d1);
    ui_lvdemos_timer(spectrum, lv_demo_music_frame, LV_DEMO_MUSIC_FRAME_MS);
}
