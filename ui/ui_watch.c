#include "ui_watch.h"

#define UI_WATCH_SIZE 240
#define UI_WATCH_C 120
#define UI_WATCH_HOUR_LEN 54
#define UI_WATCH_MIN_LEN 80
#define UI_WATCH_SEC_LEN 92
#define UI_WATCH_SEC_TAIL 20
#define UI_WATCH_DOT_Y 172
#define UI_WATCH_DOT_R 5

static lv_obj_t *ui_watch_face;
static bool ui_watch_valid;
static bool ui_watch_melody;
static uint8_t ui_watch_h, ui_watch_m, ui_watch_s;

void ui_watch_angles(uint8_t h, uint8_t m, uint8_t s, ui_watch_angles_t *out)
{
    if(m > 59) m = 59;
    if(s > 59) s = 59;
    h = (uint8_t)(h % 24U);
    out->hour = (int16_t)(((h % 12U) * 30U + m / 2U) % 360U);
    /* The tenth-of-a-degree creep is quantised to whole degrees (every 10 s). */
    out->minute = (int16_t)((m * 6U + s / 10U) % 360U);
    out->second = (int16_t)(s * 6U);
}

/* 32767-scaled trig from LVGL (integer only, LV_USE_FLOAT is off). */
static void ui_watch_point(int32_t cx, int32_t cy, int32_t deg, int32_t len, int32_t *x, int32_t *y)
{
    int32_t s = lv_trigo_sin((int16_t)deg), c = lv_trigo_cos((int16_t)deg);
    *x = cx + ((len * s + (len >= 0 ? 16384 : -16384)) / 32768);
    *y = cy - ((len * c + (len >= 0 ? 16384 : -16384)) / 32768);
}

static void ui_watch_line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                          int32_t width, uint32_t color)
{
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.p1.x = x1; line.p1.y = y1;
    line.p2.x = x2; line.p2.y = y2;
    line.width = width;
    line.color = lv_color_hex(color);
    line.round_start = 1;
    line.round_end = 1;
    lv_draw_line(layer, &line);
}

static void ui_watch_hand(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t deg, int32_t len,
                          int32_t tail, int32_t width, uint32_t color)
{
    int32_t x1, y1, x2, y2;
    ui_watch_point(cx, cy, deg, len, &x2, &y2);
    ui_watch_point(cx, cy, deg, -tail, &x1, &y1);
    ui_watch_line(layer, x1, y1, x2, y2, width, color);
}

static void ui_watch_disc(lv_layer_t *layer, int32_t x, int32_t y, int32_t r, uint32_t color)
{
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color = lv_color_hex(color);
    rect.bg_opa = LV_OPA_COVER;
    rect.radius = LV_RADIUS_CIRCLE;
    lv_area_t area = {x - r, y - r, x + r, y + r};
    lv_draw_rect(layer, &rect, &area);
}

static void ui_watch_draw(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t box;
    lv_obj_get_coords(lv_event_get_target_obj(event), &box);
    int32_t cx = box.x1 + UI_WATCH_C, cy = box.y1 + UI_WATCH_C;

    lv_draw_arc_dsc_t ring;
    lv_draw_arc_dsc_init(&ring);
    ring.color = lv_color_hex(0x2c3c4c);
    ring.width = 2;
    ring.center.x = cx;
    ring.center.y = cy;
    ring.radius = 118;
    ring.start_angle = 0;
    ring.end_angle = 360;
    lv_draw_arc(layer, &ring);

    for(int32_t i = 0; i < 12; ++i) {
        bool major = (i % 3) == 0;
        int32_t x1, y1, x2, y2;
        ui_watch_point(cx, cy, i * 30, 106 - (major ? 4 : 0), &x1, &y1);
        ui_watch_point(cx, cy, i * 30, 114, &x2, &y2);
        ui_watch_line(layer, x1, y1, x2, y2, major ? 4 : 2, major ? 0xe8f2f7 : 0x8aa0b0);
    }

    ui_watch_angles_t a;
    ui_watch_angles(ui_watch_h, ui_watch_m, ui_watch_s, &a);
    ui_watch_hand(layer, cx, cy, a.hour, UI_WATCH_HOUR_LEN, 8, 6, 0xe8f2f7);
    ui_watch_hand(layer, cx, cy, a.minute, UI_WATCH_MIN_LEN, 8, 4, 0xe8f2f7);
    ui_watch_hand(layer, cx, cy, a.second, UI_WATCH_SEC_LEN, UI_WATCH_SEC_TAIL, 2, 0xffae64);
    ui_watch_disc(layer, cx, cy, 5, 0xe8f2f7);
    ui_watch_disc(layer, cx, cy, 2, 0xffae64);
    if(ui_watch_melody) ui_watch_disc(layer, cx, cy + UI_WATCH_DOT_Y - UI_WATCH_C, UI_WATCH_DOT_R, 0x50dcca);
}

lv_obj_t *ui_watch_create(lv_obj_t *parent)
{
    ui_watch_face = lv_obj_create(parent);
    lv_obj_remove_style_all(ui_watch_face);
    lv_obj_set_pos(ui_watch_face, 0, 0);
    lv_obj_set_size(ui_watch_face, UI_WATCH_SIZE, UI_WATCH_SIZE);
    lv_obj_set_scrollable(ui_watch_face, false);
    lv_obj_set_clickable(ui_watch_face, false);
    /* Everything is drawn inside the object's bounds: no transform layer, no ext draw size. */
    lv_obj_add_event_cb(ui_watch_face, ui_watch_draw, LV_EVENT_DRAW_MAIN, NULL);
    ui_watch_valid = false;
    return ui_watch_face;
}

/* Bounding box of one hand, padded for its width and round caps. */
static void ui_watch_hand_invalidate(const lv_area_t *face, int32_t deg, int32_t len,
                                     int32_t tail, int32_t width)
{
    int32_t cx = face->x1 + UI_WATCH_C, cy = face->y1 + UI_WATCH_C;
    int32_t x1, y1, x2, y2;
    ui_watch_point(cx, cy, deg, len, &x2, &y2);
    ui_watch_point(cx, cy, deg, -tail, &x1, &y1);
    int32_t pad = width / 2 + 2;
    lv_area_t a;
    a.x1 = (x1 < x2 ? x1 : x2) - pad;
    a.y1 = (y1 < y2 ? y1 : y2) - pad;
    a.x2 = (x1 > x2 ? x1 : x2) + pad;
    a.y2 = (y1 > y2 ? y1 : y2) + pad;
    lv_obj_invalidate_area(ui_watch_face, &a);
}

void ui_watch_set_time(uint8_t h, uint8_t m, uint8_t s)
{
    if(m > 59) m = 59;
    if(s > 59) s = 59;
    h = (uint8_t)(h % 24U);
    if(ui_watch_valid && h == ui_watch_h && m == ui_watch_m && s == ui_watch_s) return;
    ui_watch_angles_t o, n;
    ui_watch_angles(ui_watch_h, ui_watch_m, ui_watch_s, &o);
    ui_watch_angles(h, m, s, &n);
    bool first = !ui_watch_valid;
    ui_watch_h = h; ui_watch_m = m; ui_watch_s = s;
    ui_watch_valid = true;
    if(ui_watch_face == NULL) return;
    if(first) { lv_obj_invalidate(ui_watch_face); return; }
    lv_area_t face;
    lv_obj_get_coords(ui_watch_face, &face);
    /* Old and new box of each moved hand; LVGL joins overlapping ones. */
    if(o.hour != n.hour) {
        ui_watch_hand_invalidate(&face, o.hour, UI_WATCH_HOUR_LEN, 8, 6);
        ui_watch_hand_invalidate(&face, n.hour, UI_WATCH_HOUR_LEN, 8, 6);
    }
    if(o.minute != n.minute) {
        ui_watch_hand_invalidate(&face, o.minute, UI_WATCH_MIN_LEN, 8, 4);
        ui_watch_hand_invalidate(&face, n.minute, UI_WATCH_MIN_LEN, 8, 4);
    }
    /* The second hand crosses the others, so it is redrawn with every change. */
    ui_watch_hand_invalidate(&face, o.second, UI_WATCH_SEC_LEN, UI_WATCH_SEC_TAIL, 2);
    ui_watch_hand_invalidate(&face, n.second, UI_WATCH_SEC_LEN, UI_WATCH_SEC_TAIL, 2);
}

void ui_watch_set_melody(bool on)
{
    if(on == ui_watch_melody) return;
    ui_watch_melody = on;
    if(ui_watch_face == NULL) return;
    lv_area_t face;
    lv_obj_get_coords(ui_watch_face, &face);
    int32_t cx = face.x1 + UI_WATCH_C, cy = face.y1 + UI_WATCH_DOT_Y;
    lv_area_t dot = {cx - UI_WATCH_DOT_R - 1, cy - UI_WATCH_DOT_R - 1,
                     cx + UI_WATCH_DOT_R + 1, cy + UI_WATCH_DOT_R + 1};
    lv_obj_invalidate_area(ui_watch_face, &dot);
}
