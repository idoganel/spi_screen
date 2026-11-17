#include "ui_fan.h"
#include "ui_fan_atlas.h"

static lv_obj_t *ui_fan_arc;
static lv_obj_t *ui_fan_speed;
static lv_obj_t *ui_fan_temp;
static lv_obj_t *ui_fan_mode;
static lv_obj_t *ui_fan_heat[3];
static lv_obj_t *ui_fan_icon;
static ui_fan_state_t ui_fan_previous;
static bool ui_fan_valid;
static uint16_t ui_fan_phase;

static lv_obj_t *ui_fan_label(lv_obj_t *parent, int32_t y, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xe8f2f7), 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

static void ui_fan_draw(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target_obj(event);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    static lv_image_dsc_t image = {
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8,
                   .w = 36, .h = 36, .stride = 36},
        .data_size = 36 * 36
    };
    /* Alpha keeps the arc visible where the icon overlaps its top edge.
     * The CPU reads flash; DMA still reads only the existing draw bands. */
    image.data = ui_fan_atlas[ui_fan_phase];
    lv_draw_image_dsc_t draw;
    lv_draw_image_dsc_init(&draw);
    draw.src = &image;
    draw.recolor = lv_color_hex(0x50dcca);
    draw.recolor_opa = LV_OPA_COVER;
    area.x1 += 2;
    area.y1 += 2;
    area.x2 = area.x1 + 35;
    area.y2 = area.y1 + 35;
    lv_draw_image(lv_event_get_layer(event), &draw, &area);
}

void ui_fan_create(lv_display_t *disp)
{
    lv_obj_t *screen = lv_display_get_screen_active(disp);
    lv_obj_clean(screen);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101b27), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);

    ui_fan_arc = lv_arc_create(screen);
    lv_obj_remove_style_all(ui_fan_arc);
    lv_obj_set_size(ui_fan_arc, 226, 226);
    lv_obj_center(ui_fan_arc);
    lv_arc_set_bg_angles(ui_fan_arc, 135, 45);
    lv_arc_set_range(ui_fan_arc, 0, 100);
    lv_obj_set_style_arc_width(ui_fan_arc, 11, LV_PART_MAIN);
    lv_obj_set_style_arc_color(ui_fan_arc, lv_color_hex(0x2c3c4c), LV_PART_MAIN);
    lv_obj_set_style_arc_width(ui_fan_arc, 11, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ui_fan_arc, lv_color_hex(0x50dcca), LV_PART_INDICATOR);
    lv_obj_set_clickable(ui_fan_arc, false);

    /* This opaque island lets LVGL stop its cover search before the arc when
     * only text changes. Its corners stay inside the ring (or its bottom gap). */
    lv_obj_t *content = lv_obj_create(screen);
    lv_obj_remove_style_all(content);
    lv_obj_set_pos(content, 60, 51);
    lv_obj_set_size(content, 120, 164);
    lv_obj_set_style_bg_color(content, lv_color_hex(0x101b27), 0);
    lv_obj_set_style_bg_opa(content, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(content, false);

    lv_label_set_text(ui_fan_label(content, 2, &lv_font_montserrat_14), "DRYER / FAN");
    ui_fan_speed = ui_fan_label(content, 21, &lv_font_montserrat_48);
    lv_label_set_text(ui_fan_label(content, 73, &lv_font_montserrat_14), "FAN SPEED %");
    ui_fan_temp = ui_fan_label(content, 99, &lv_font_montserrat_20);
    for(int32_t i = 0; i < 3; ++i) {
        ui_fan_heat[i] = lv_obj_create(content);
        lv_obj_remove_style_all(ui_fan_heat[i]);
        lv_obj_set_pos(ui_fan_heat[i], 33 + i * 19, 129);
        lv_obj_set_size(ui_fan_heat[i], 16, 5);
        lv_obj_set_style_bg_opa(ui_fan_heat[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(ui_fan_heat[i], 2, 0);
    }
    ui_fan_mode = ui_fan_label(content, 145, &lv_font_montserrat_14);
    ui_fan_icon = lv_obj_create(screen);
    lv_obj_remove_style_all(ui_fan_icon);
    lv_obj_set_size(ui_fan_icon, 40, 40);
    lv_obj_set_pos(ui_fan_icon, 100, 12);
    /* Keep custom drawing inside this object's bounds: no transform layer. */
    lv_obj_add_event_cb(ui_fan_icon, ui_fan_draw, LV_EVENT_DRAW_MAIN, NULL);
    ui_fan_phase = 0;
    ui_fan_valid = false;
    ui_fan_state_t initial = {0, 220, 0, 0};
    ui_fan_set_state(&initial);
}

void ui_fan_set_state(const ui_fan_state_t *state)
{
    static const char *const modes[] = {"OFF", "COOL", "WARM", "HOT"};
    if(state == NULL || ui_fan_arc == NULL) return;
    ui_fan_state_t next = *state;
    if(next.speed_pct > 100) next.speed_pct = 100;
    if(next.heat_level > 3) next.heat_level = 3;
    if(next.mode > 3) next.mode = 3;
    if(!ui_fan_valid || next.speed_pct != ui_fan_previous.speed_pct) {
        lv_arc_set_value(ui_fan_arc, next.speed_pct);
        lv_label_set_text_fmt(ui_fan_speed, "%u", (unsigned)next.speed_pct);
    }
    if(!ui_fan_valid || next.temp_c_x10 != ui_fan_previous.temp_c_x10) {
        int32_t temp = next.temp_c_x10;
        uint32_t magnitude = (uint32_t)(temp < 0 ? -temp : temp);
        lv_label_set_text_fmt(ui_fan_temp, "%s%u.%u C", temp < 0 ? "-" : "",
                              (unsigned)(magnitude / 10), (unsigned)(magnitude % 10));
    }
    if(!ui_fan_valid || next.heat_level != ui_fan_previous.heat_level) {
        for(uint32_t i = 0; i < 3; ++i) {
            lv_obj_set_style_bg_color(ui_fan_heat[i],
                lv_color_hex(i < next.heat_level ? 0xffae64 : 0x2c3c4c), 0);
        }
    }
    if(!ui_fan_valid || next.mode != ui_fan_previous.mode) {
        lv_label_set_text(ui_fan_mode, modes[next.mode]);
    }
    ui_fan_previous = next;
    ui_fan_valid = true;
}

void ui_fan_set_phase(uint16_t angle_deg)
{
    uint16_t phase = angle_deg % 120U;
    if(ui_fan_icon != NULL && phase != ui_fan_phase) {
        ui_fan_phase = phase;
        lv_obj_invalidate(ui_fan_icon);
    }
}
