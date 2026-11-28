/* Adapted from LVGL demos/music/lv_demo_music_main.c and assets/spectrum_1.h.
 * Copyright (c) 2025 LVGL Kft
 * SPDX-License-Identifier: MIT
 *
 * The upstream demo draws one anti-aliased triangle per bar. LVGL fills a triangle through
 * per-pixel masks over its whole bounding box, and a diagonal bar's box is mostly empty, so
 * 32 of them cost 48.8 ms per frame on the CC35xx (18.6 fps). Each bar is a convex quad here,
 * scanned straight into the render band with a one-pixel horizontal anti-aliasing blend at the
 * span ends. LVGL runs draw tasks as they are created (no RTOS draw thread), so these writes
 * land after the background and before the child label, in order. Other color formats fall
 * back to lv_draw_triangle.
 */
#include "ui_lvdemos.h"
#include "spectrum_1.h"

#define LV_DEMO_MUSIC_BARS 32
#define LV_DEMO_MUSIC_FRAME_MS 33U
#define LV_DEMO_MUSIC_HUB 44       /* radius of the center disc, which hides the bar roots */
#define LV_DEMO_MUSIC_ROOT 40      /* bars start inside the disc: no gap, and less to scan */
#define LV_DEMO_MUSIC_BASE 58      /* quiet bar length */
#define LV_DEMO_MUSIC_REACH 44     /* extra length of the loudest bar */
#define LV_DEMO_MUSIC_SPREAD 7     /* bar width in degrees */
#define LV_DEMO_MUSIC_FRAC 8       /* fixed-point bits of the coordinates below */

static uint32_t lv_demo_music_start, lv_demo_music_sample;
static uint8_t lv_demo_music_level[LV_DEMO_MUSIC_BARS];
static int32_t lv_demo_music_turn;
static lv_point_t lv_demo_music_center;

static int32_t lv_demo_music_sin(int32_t angle, int32_t radius)
{
    return lv_trigo_sin((int16_t)(angle % 360)) * radius / LV_TRIGO_SIN_MAX;
}

/* The upstream radial spectrum tapers each of four bands across neighboring bars. */
static void lv_demo_music_levels(uint32_t frame)
{
    const uint8_t *sample = lv_demo_music_spectrum[frame % LV_DEMO_MUSIC_SAMPLES];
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
    for (int32_t i = 0; i < LV_DEMO_MUSIC_BARS; ++i) {
        lv_demo_music_level[i] = (uint8_t)(radius[i] * 3 > LV_DEMO_MUSIC_REACH ? LV_DEMO_MUSIC_REACH : radius[i] * 3);
    }
    lv_demo_music_turn = (int32_t)(frame % 360);
}

/* One side of a bar, from its upper end: x is the 24.8 intercept at y_top, slope is dx per dy in
 * 16.16. Rows sample at their centers, so a span's x range is exact for a straight edge. */
typedef struct { int32_t y_top, y_bottom, x, slope; } lv_demo_music_edge_t;
typedef struct {
    lv_point_t corner[4];          /* 24.8, in perimeter order: tip and root of one side, then of the other */
    int32_t y_first, y_last;       /* pixel rows that can be touched */
    lv_demo_music_edge_t edge[4];
} lv_demo_music_bar_t;

static void lv_demo_music_edge(lv_demo_music_edge_t *edge, lv_point_t a, lv_point_t b)
{
    if (a.y > b.y) {
        lv_point_t swap = a;
        a = b;
        b = swap;
    }
    edge->y_top = a.y;
    edge->y_bottom = b.y;
    edge->x = a.x;
    /* |dx| < 128 px, so dx << 16 stays inside 32 bits. */
    edge->slope = b.y == a.y ? 0 : ((b.x - a.x) * 65536) / (b.y - a.y);
}

static void lv_demo_music_bar(lv_demo_music_bar_t *bar, int32_t index)
{
    int32_t outer = LV_DEMO_MUSIC_BASE + lv_demo_music_level[index];
    int32_t angle = (index * 360 / LV_DEMO_MUSIC_BARS + lv_demo_music_turn) % 360;
    int32_t top = INT32_MAX, bottom = INT32_MIN;
    for (int32_t side = 0; side < 2; ++side) {
        int32_t a = angle + side * LV_DEMO_MUSIC_SPREAD;
        /* tip(a), root(a), root(a+spread), tip(a+spread): consecutive corners share an edge. */
        for (int32_t end = 0; end < 2; ++end) {
            int32_t radius = ((side + end) & 1) ? LV_DEMO_MUSIC_ROOT : outer;
            lv_point_t *corner = &bar->corner[side * 2 + end];
            corner->x = lv_demo_music_center.x * 256 + lv_demo_music_sin(a + 90, radius * 256);
            corner->y = lv_demo_music_center.y * 256 + lv_demo_music_sin(a, radius * 256);
            if (corner->y < top) { top = corner->y; }
            if (corner->y > bottom) { bottom = corner->y; }
        }
    }
    bar->y_first = top >> LV_DEMO_MUSIC_FRAC;
    bar->y_last = bottom >> LV_DEMO_MUSIC_FRAC;
}

static lv_color_t lv_demo_music_color(int32_t index)
{
    return lv_color_mix(lv_color_hex(0xf595c4), lv_color_hex(0x6379dd),
                        (uint8_t)(lv_demo_music_level[index] * 255 / LV_DEMO_MUSIC_REACH));
}

static uint16_t lv_demo_music_rgb565(lv_color_t color)
{
    return (uint16_t)(((color.red & 0xf8) << 8) | ((color.green & 0xfc) << 3) | (color.blue >> 3));
}

static uint16_t lv_demo_music_swap(uint16_t pixel)
{
    return (uint16_t)((pixel << 8) | (pixel >> 8));
}

/* Blend one pixel at alpha/256 (5-bit steps, using the two-fields-per-word 565 trick). */
static void lv_demo_music_blend(uint16_t *pixel, uint16_t color, int32_t alpha, bool swapped)
{
    uint32_t steps = (uint32_t)alpha >> 3;
    if (steps == 0) { return; }
    if (steps >= 32) {
        *pixel = swapped ? lv_demo_music_swap(color) : color;
        return;
    }
    uint32_t back = swapped ? lv_demo_music_swap(*pixel) : *pixel;
    uint32_t b = (back | (back << 16)) & 0x07e0f81fU;
    uint32_t f = (color | ((uint32_t)color << 16)) & 0x07e0f81fU;
    uint32_t mixed = (((f - b) * steps >> 5) + b) & 0x07e0f81fU;
    mixed |= mixed >> 16;
    *pixel = swapped ? lv_demo_music_swap((uint16_t)mixed) : (uint16_t)mixed;
}

/* Fill [left, right) in 24.8 columns of one row. The two end pixels blend by coverage. */
static void lv_demo_music_span(uint16_t *row, int32_t row_x, const lv_area_t *clip, int32_t left, int32_t right,
                               uint16_t color, bool swapped)
{
    if (right <= left) { return; }
    int32_t first = left >> LV_DEMO_MUSIC_FRAC, last = (right - 1) >> LV_DEMO_MUSIC_FRAC;
    if (last < clip->x1 || first > clip->x2) { return; }
    if (first == last) {
        lv_demo_music_blend(&row[first - row_x], color, right - left, swapped);
        return;
    }
    if (first >= clip->x1) { lv_demo_music_blend(&row[first - row_x], color, 256 - (left & 255), swapped); }
    if (last <= clip->x2) { lv_demo_music_blend(&row[last - row_x], color, right - (last << LV_DEMO_MUSIC_FRAC), swapped); }
    ++first;
    --last;
    if (first < clip->x1) { first = clip->x1; }
    if (last > clip->x2) { last = clip->x2; }
    uint16_t solid = swapped ? lv_demo_music_swap(color) : color;
    for (int32_t x = first; x <= last; ++x) { row[x - row_x] = solid; }
}

static uint32_t lv_demo_music_isqrt(uint32_t value)
{
    uint32_t root = 0;
    for (uint32_t bit = 1U << 15; bit; bit >>= 1) {
        uint32_t next = root | bit;
        if (next * next <= value) { root = next; }
    }
    return root;
}

static uint16_t *lv_demo_music_row(lv_layer_t *layer, int32_t y)
{
    return lv_draw_layer_go_to_xy(layer, 0, y - layer->buf_area.y1);
}

static void lv_demo_music_raster(lv_layer_t *layer, const lv_area_t *clip, bool swapped)
{
    int32_t row_x = layer->buf_area.x1;
    for (int32_t i = 0; i < LV_DEMO_MUSIC_BARS; ++i) {
        lv_demo_music_bar_t bar;
        lv_demo_music_bar(&bar, i);
        int32_t y1 = bar.y_first > clip->y1 ? bar.y_first : clip->y1;
        int32_t y2 = bar.y_last < clip->y2 ? bar.y_last : clip->y2;
        if (y1 > y2) { continue; }
        for (int32_t k = 0; k < 4; ++k) { lv_demo_music_edge(&bar.edge[k], bar.corner[k], bar.corner[(k + 1) % 4]); }
        uint16_t color = lv_demo_music_rgb565(lv_demo_music_color(i));
        for (int32_t y = y1; y <= y2; ++y) {
            int32_t center = y * 256 + 128, left = INT32_MAX, right = INT32_MIN;
            for (int32_t k = 0; k < 4; ++k) {
                const lv_demo_music_edge_t *edge = &bar.edge[k];
                if (center < edge->y_top || center >= edge->y_bottom) { continue; }
                int32_t x = edge->x + (int32_t)(((int64_t)(center - edge->y_top) * edge->slope) >> 16);
                if (x < left) { left = x; }
                if (x > right) { right = x; }
            }
            lv_demo_music_span(lv_demo_music_row(layer, y), row_x, clip, left, right, color, swapped);
        }
    }

    /* The center disc, drawn after the bars it covers. */
    uint16_t hub = lv_demo_music_rgb565(lv_color_hex(0x182632));
    int32_t hub_top = lv_demo_music_center.y - LV_DEMO_MUSIC_HUB, hub_bottom = lv_demo_music_center.y + LV_DEMO_MUSIC_HUB;
    int32_t cx = lv_demo_music_center.x * 256;
    for (int32_t y = hub_top > clip->y1 ? hub_top : clip->y1; y < hub_bottom && y <= clip->y2; ++y) {
        int32_t dy = (y - lv_demo_music_center.y) * 256 + 128;
        int32_t half = (int32_t)lv_demo_music_isqrt((uint32_t)(LV_DEMO_MUSIC_HUB * 256 * LV_DEMO_MUSIC_HUB * 256 - dy * dy));
        lv_demo_music_span(lv_demo_music_row(layer, y), row_x, clip, cx - half, cx + half, hub, swapped);
    }
}

static void lv_demo_music_fallback(lv_layer_t *layer)
{
    lv_draw_triangle_dsc_t triangle;
    lv_draw_triangle_dsc_init(&triangle);
    triangle.opa = LV_OPA_COVER;
    for (int32_t i = 0; i < LV_DEMO_MUSIC_BARS; ++i) {
        lv_demo_music_bar_t bar;
        lv_demo_music_bar(&bar, i);
        triangle.color = lv_demo_music_color(i);
        /* A convex quad in perimeter order splits along its 0-2 diagonal. */
        static const uint8_t split[2][3] = {{0, 1, 2}, {0, 2, 3}};
        for (int32_t half = 0; half < 2; ++half) {
            for (int32_t k = 0; k < 3; ++k) {
                const lv_point_t *corner = &bar.corner[split[half][k]];
                triangle.p[k].x = (lv_value_precise_t)corner->x / 256;
                triangle.p[k].y = (lv_value_precise_t)corner->y / 256;
            }
            lv_draw_triangle(layer, &triangle);
        }
    }
}

static void lv_demo_music_draw(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_color_format_t format = layer->color_format;
    if (format == LV_COLOR_FORMAT_RGB565 || format == LV_COLOR_FORMAT_RGB565_SWAPPED) {
        lv_area_t clip = layer->_clip_area;
#if LV_USE_OS != LV_OS_NONE
        /* The simulator renders on LVGL's draw thread: let the tasks queued so far (the
         * background) finish before writing over them. The board has no draw thread. */
        while (layer->draw_task_head) {
            lv_draw_dispatch();
            lv_draw_wait_for_finish();
        }
#endif
        lv_demo_music_raster(layer, &clip, format == LV_COLOR_FORMAT_RGB565_SWAPPED);
    } else {
        lv_demo_music_fallback(layer);
    }
}

static void lv_demo_music_place(lv_obj_t *spectrum, lv_area_t *area)
{
    lv_obj_get_coords(spectrum, area);
    lv_demo_music_center.x = area->x1 + lv_area_get_width(area) / 2;
    lv_demo_music_center.y = area->y1 + lv_area_get_height(area) / 2;
}

static void lv_demo_music_frame(lv_timer_t *timer)
{
    lv_obj_t *spectrum = lv_timer_get_user_data(timer);
    /* The board can spend several ticks flushing bands from one refresh. */
    lv_demo_music_sample = lv_tick_elaps(lv_demo_music_start) / LV_DEMO_MUSIC_FRAME_MS;
    lv_area_t area, dirty;
    lv_demo_music_place(spectrum, &area);
    lv_demo_music_levels(lv_demo_music_sample);
    /* Only the bars' square changes; the rest of the panel keeps its pixels. */
    int32_t reach = LV_DEMO_MUSIC_BASE + LV_DEMO_MUSIC_REACH + 1;
    dirty.x1 = lv_demo_music_center.x - reach - area.x1;
    dirty.y1 = lv_demo_music_center.y - reach - area.y1;
    dirty.x2 = lv_demo_music_center.x + reach - area.x1;
    dirty.y2 = lv_demo_music_center.y + reach - area.y1;
    lv_obj_invalidate_area(spectrum, &dirty);
}

void ui_lvdemos_music(lv_obj_t *root)
{
    ui_lvdemos_label(root, "Music visualizer", 12, 9, &lv_font_montserrat_20, 0x9aeed9);
    lv_obj_t *spectrum = ui_lvdemos_box(root, 0, 26, 240, 214, 0x101922, 0);
    lv_demo_music_start = lv_tick_get();
    lv_demo_music_sample = 0;
    lv_demo_music_levels(0);
    lv_obj_add_event_cb(spectrum, lv_demo_music_draw, LV_EVENT_DRAW_MAIN, NULL);
    ui_lvdemos_label(spectrum, LV_SYMBOL_AUDIO, 110, 96, &lv_font_montserrat_20, 0xffb4d1);
    ui_lvdemos_timer(spectrum, lv_demo_music_frame, LV_DEMO_MUSIC_FRAME_MS);
    /* The center is needed by the first draw, before the first timer tick. */
    lv_area_t area;
    lv_obj_update_layout(spectrum);
    lv_demo_music_place(spectrum, &area);
}
