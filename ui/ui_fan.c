#include "ui_fan.h"
#include "ui_fan_atlas.h"
#include "ui_demo.h"
#include <string.h>

static lv_obj_t *ui_fan_arc;
static lv_obj_t *ui_fan_speed;
static lv_obj_t *ui_fan_caption;
static lv_obj_t *ui_fan_temp;
static lv_obj_t *ui_fan_mode;
static lv_obj_t *ui_fan_heat[3];
static lv_obj_t *ui_fan_icon;
#define UI_FAN_TILE 40
static lv_draw_buf_t *ui_fan_tile;
static int32_t ui_fan_rows;
static ui_fan_state_t ui_fan_previous;
static bool ui_fan_valid;
static uint16_t ui_fan_phase;
static uint16_t ui_fan_number;          /* what the big label shows */
static uint16_t ui_fan_live_rpm_value;  /* last measured RPM from the platform feed */
static ui_fan_speed_cb_t ui_fan_speed_cb;
static lv_group_t *ui_fan_focus_group;
static lv_obj_t *ui_fan_items[UI_CTRL_FOCUS_COUNT];
static ui_ctrl_t ui_fan_ctrl;
static void ui_fan_focus(lv_group_t *group);

lv_group_t *ui_fan_group(void) { return ui_fan_focus_group; }
const ui_ctrl_t *ui_fan_control(void) { return &ui_fan_ctrl; }

void ui_fan_set_control(const ui_ctrl_t *ctrl)
{
    ui_fan_ctrl = *ctrl;
    ui_ctrl_set(&ui_fan_ctrl, ctrl->speed_pct, ctrl->mode, ctrl->heat_level);
    if((unsigned)ui_fan_ctrl.focus >= UI_CTRL_FOCUS_COUNT) ui_fan_ctrl.focus = UI_CTRL_SPEED;
    if(!ui_fan_focus_group || lv_group_get_obj_count(ui_fan_focus_group) != UI_CTRL_FOCUS_COUNT) return;
    lv_group_focus_obj(ui_fan_items[ui_fan_ctrl.focus]);
    ui_fan_focus(ui_fan_focus_group);
    ui_fan_state_t state = {ui_fan_ctrl.speed_pct, ui_fan_previous.temp_c_x10,
                            ui_fan_ctrl.heat_level, ui_fan_ctrl.mode};
    /* After a benchmark the labels still hold its last frame: redraw them all. */
    if(ui_demo_get_profile() == UI_DEMO_LIVE) ui_fan_valid = false;
    ui_fan_set_state(&state);
}

static void ui_fan_focus(lv_group_t *group)
{
    lv_obj_t *focused = lv_group_get_focused(group);
    for(unsigned i = 0; i < UI_CTRL_FOCUS_COUNT; ++i) {
        if(focused == ui_fan_items[i]) ui_fan_ctrl.focus = (ui_ctrl_focus_t)i;
    }
    /* Keep the benchmark's draw styles unchanged until a user takes control. */
    ui_demo_profile_t profile = ui_demo_get_profile();
    if(profile != UI_DEMO_OFF && profile != UI_DEMO_LIVE) return;
    /* Focus styling is confined to labels and the tiny heat segments. In LIVE the big
     * number is the measurement, so the speed focus marks the caption that names the duty. */
    lv_obj_set_style_text_color(profile == UI_DEMO_LIVE ? ui_fan_caption : ui_fan_speed,
        lv_color_hex(ui_fan_ctrl.focus == UI_CTRL_SPEED ? 0x50dcca : 0xe8f2f7), 0);
    lv_obj_set_style_text_color(ui_fan_mode,
        lv_color_hex(ui_fan_ctrl.focus == UI_CTRL_MODE ? 0x50dcca : 0xe8f2f7), 0);
    for(unsigned i = 0; i < 3; ++i) {
        lv_obj_set_style_border_color(ui_fan_heat[i], lv_color_hex(0x50dcca), 0);
        lv_obj_set_style_border_width(ui_fan_heat[i], ui_fan_ctrl.focus == UI_CTRL_HEAT ? 1 : 0, 0);
    }
}

void ui_fan_input(int32_t steps, bool click)
{
    /* LIVE is the product screen: the user edits the commanded duty and the profile stays. */
    bool live = ui_demo_get_profile() == UI_DEMO_LIVE;
    bool takeover = !live && ui_demo_get_profile() != UI_DEMO_OFF;
    if(!live) ui_demo_set_profile(UI_DEMO_OFF);
    if(!ui_fan_focus_group || lv_group_get_obj_count(ui_fan_focus_group) != UI_CTRL_FOCUS_COUNT) return;
    lv_obj_t *focused = lv_group_get_focused(ui_fan_focus_group);
    for(unsigned i = 0; i < UI_CTRL_FOCUS_COUNT; ++i) {
        if(focused == ui_fan_items[i] && ui_fan_ctrl.focus != (ui_ctrl_focus_t)i) {
            ui_fan_ctrl.focus = (ui_ctrl_focus_t)i;
            takeover = true;
        }
    }
    if(click) {
        ui_ctrl_click(&ui_fan_ctrl);
        lv_group_focus_obj(ui_fan_items[ui_fan_ctrl.focus]);
    }
    if(takeover || click) ui_fan_focus(ui_fan_focus_group);
    uint8_t speed_before = ui_fan_ctrl.speed_pct;
    ui_ctrl_turn(&ui_fan_ctrl, steps);
    ui_fan_state_t state = ui_fan_previous;
    state.speed_pct = ui_fan_ctrl.speed_pct;
    state.mode = ui_fan_ctrl.mode;
    state.heat_level = ui_fan_ctrl.heat_level;
    ui_fan_set_state(&state);
    /* The only place that commands the fan: a user change, never a displayed value. */
    if(live && ui_fan_speed_cb && ui_fan_ctrl.speed_pct != speed_before)
        ui_fan_speed_cb(ui_fan_ctrl.speed_pct);
}

void ui_fan_key(uint32_t key)
{
    if(key == LV_KEY_RIGHT || key == LV_KEY_UP) ui_fan_input(1, false);
    else if(key == LV_KEY_LEFT || key == LV_KEY_DOWN) ui_fan_input(-1, false);
    else if(key == LV_KEY_ENTER) ui_fan_input(0, true);
}

static lv_obj_t *ui_fan_label(lv_obj_t *parent, int32_t y, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xe8f2f7), 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

/* Colour-only style edits need not send STYLE_CHANGED. Compare the resolved
 * styles, including state-dependent ones, before claiming opaque coverage. */
static bool ui_fan_cached(lv_color_format_t format)
{
    typedef struct {
        lv_draw_arc_dsc_t track, indicator;
        uint32_t background, format, duty;
    } ui_fan_key_t;
    static ui_fan_key_t previous;
    ui_fan_key_t key;
    /* LVGL zeroes both descriptors, including padding, before resolving
     * the same colours, widths, opacities and caps used by the widget. */
    lv_draw_arc_dsc_init(&key.track);
    lv_obj_init_draw_arc_dsc(ui_fan_arc, LV_PART_MAIN, &key.track);
    lv_draw_arc_dsc_init(&key.indicator);
    lv_obj_init_draw_arc_dsc(ui_fan_arc, LV_PART_INDICATOR, &key.indicator);
    key.background = lv_color_to_u32(lv_obj_get_style_bg_color_filtered(lv_obj_get_parent(ui_fan_icon), LV_PART_MAIN));
    key.format = format;
    key.duty = (uint32_t)lv_arc_get_value(ui_fan_arc);
    if(memcmp(&previous, &key, sizeof(key))) {
        memcpy(&previous, &key, sizeof(key));
        ui_fan_rows = 0;
    }
    return ui_fan_rows == UI_FAN_TILE;
}

static void ui_fan_cover(lv_event_t *event)
{
    if(ui_fan_cached(lv_display_get_color_format(lv_obj_get_display(ui_fan_icon)))) {
        /* The cover search has checked containment. Skip the transparent base
         * object's veto only when the entire tile can be restored. */
        lv_event_stop_processing(event);
    }
}

static void ui_fan_release(lv_event_t *event)
{
    (void)event;
    if(ui_fan_tile) lv_draw_buf_destroy(ui_fan_tile);
    ui_fan_tile = NULL;
    ui_fan_rows = 0;
}

static void ui_fan_backdrop(lv_layer_t *layer, const lv_area_t *area)
{
    bool cached = ui_fan_cached(layer->color_format);
    /* Collect contiguous complete rows from the normal partial render, before
     * the A8 blades. A narrow clip or allocation failure stays transparent. */
    lv_area_t band = layer->_clip_area;
    if(!cached && (band.x1 != area->x1 || band.x2 != area->x2 || band.y1 > area->y1 + ui_fan_rows)) return;
    if(ui_fan_tile && ui_fan_tile->header.cf != (uint32_t)layer->color_format) ui_fan_release(NULL);
    if(!ui_fan_tile) {
        if(layer->color_format != LV_COLOR_FORMAT_RGB565 && layer->color_format != LV_COLOR_FORMAT_RGB565_SWAPPED) return;
        ui_fan_tile = lv_draw_buf_create(UI_FAN_TILE, UI_FAN_TILE, layer->color_format, 0);
        if(!ui_fan_tile) return;
    }
    /* Finish earlier draws before accessing the software renderer's band. */
    while(layer->draw_task_head) {
        lv_draw_dispatch_wait_for_request();
        lv_draw_dispatch();
    }
    lv_area_t tile = band;
    lv_area_move(&tile, -area->x1, -area->y1);
    lv_area_move(&band, -layer->buf_area.x1, -layer->buf_area.y1);
    if(cached) {
        lv_draw_buf_copy(layer->draw_buf, &band, ui_fan_tile, &tile);
    }
    else {
        lv_draw_buf_copy(ui_fan_tile, &tile, layer->draw_buf, &band);
        if(tile.y2 >= ui_fan_rows) ui_fan_rows = tile.y2 + 1;
    }
}

static void ui_fan_draw(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target_obj(event);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    ui_fan_backdrop(lv_event_get_layer(event), &area);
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
    ui_fan_create_in(lv_display_get_screen_active(disp));
}

void ui_fan_create_in(lv_obj_t *screen)
{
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
    lv_obj_set_event_bubble(content, true);

    lv_label_set_text(ui_fan_label(content, 2, &lv_font_montserrat_14), "DRYER / FAN");
    ui_fan_speed = ui_fan_label(content, 21, &lv_font_montserrat_48);
    ui_fan_caption = ui_fan_label(content, 73, &lv_font_montserrat_14);
    lv_label_set_text(ui_fan_caption, "FAN SPEED %");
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
    lv_obj_set_size(ui_fan_icon, UI_FAN_TILE, UI_FAN_TILE);
    lv_obj_set_pos(ui_fan_icon, 100, 12);
    /* Keep custom drawing inside this object's bounds: no transform layer. */
    lv_obj_add_event_cb(ui_fan_icon, ui_fan_cover, LV_EVENT_COVER_CHECK | LV_EVENT_PREPROCESS, NULL);
    lv_obj_add_event_cb(ui_fan_icon, ui_fan_release, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(ui_fan_icon, ui_fan_draw, LV_EVENT_DRAW_MAIN, NULL);
    ui_fan_phase = 0;
    ui_fan_valid = false;
    if(!ui_fan_focus_group) ui_fan_focus_group = lv_group_create();
    lv_group_set_focus_cb(ui_fan_focus_group, NULL);
    lv_group_remove_all_objs(ui_fan_focus_group);
    ui_fan_items[UI_CTRL_SPEED] = ui_fan_arc;
    ui_fan_items[UI_CTRL_MODE] = ui_fan_mode;
    ui_fan_items[UI_CTRL_HEAT] = ui_fan_heat[0];
    for(unsigned i = 0; i < UI_CTRL_FOCUS_COUNT; ++i) {
        lv_obj_set_event_bubble(ui_fan_items[i], true);
        lv_group_add_obj(ui_fan_focus_group, ui_fan_items[i]);
    }
    lv_group_focus_obj(ui_fan_items[ui_fan_ctrl.focus]);
    lv_group_set_editing(ui_fan_focus_group, true);
    ui_fan_focus(ui_fan_focus_group);
    ui_fan_state_t initial = {ui_fan_ctrl.speed_pct, 220, ui_fan_ctrl.heat_level, ui_fan_ctrl.mode};
    ui_fan_set_state(&initial);
}

void ui_fan_set_state(const ui_fan_state_t *state)
{
    static const char *const modes[] = {"OFF", "COOL", "WARM", "HOT"};
    if(state == NULL || ui_fan_arc == NULL) return;
    bool live = ui_demo_get_profile() == UI_DEMO_LIVE;
    ui_fan_state_t next = *state;
    if(live) next.temp_c_x10 = UI_FAN_TEMP_NONE;   /* no sensor: never show a made-up value */
    if(next.speed_pct > 100) next.speed_pct = 100;
    if(next.heat_level > 3) next.heat_level = 3;
    if(next.mode > 3) next.mode = 3;
    ui_ctrl_set(&ui_fan_ctrl, next.speed_pct, next.mode, next.heat_level);
    uint16_t number = live ? ui_fan_live_rpm_value : next.speed_pct;
    if(!ui_fan_valid || number != ui_fan_number) {
        ui_fan_number = number;
        lv_label_set_text_fmt(ui_fan_speed, "%u", (unsigned)number);
    }
    if(!ui_fan_valid || next.speed_pct != ui_fan_previous.speed_pct) {
        lv_arc_set_value(ui_fan_arc, next.speed_pct);
        if(live) lv_label_set_text_fmt(ui_fan_caption, "RPM  PWM %u%%", (unsigned)next.speed_pct);
    }
    if(!ui_fan_valid || next.temp_c_x10 != ui_fan_previous.temp_c_x10) {
        int32_t temp = next.temp_c_x10;
        uint32_t magnitude = (uint32_t)(temp < 0 ? -temp : temp);
        if(temp == UI_FAN_TEMP_NONE) lv_label_set_text(ui_fan_temp, "--.- C");
        else lv_label_set_text_fmt(ui_fan_temp, "%s%u.%u C", temp < 0 ? "-" : "",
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

void ui_fan_set_speed_cb(ui_fan_speed_cb_t cb) { ui_fan_speed_cb = cb; }
uint16_t ui_fan_live_rpm(void) { return ui_fan_live_rpm_value; }

void ui_fan_set_live(uint16_t rpm, uint8_t duty_pct)
{
    if(ui_fan_arc == NULL || ui_demo_get_profile() != UI_DEMO_LIVE) return;
    ui_fan_live_rpm_value = rpm;
    /* Renders only what changed. Heat and mode are the user's, so keep them. */
    ui_fan_state_t state = ui_fan_previous;
    state.speed_pct = duty_pct;
    ui_fan_set_state(&state);
}

void ui_fan_set_phase(uint16_t angle_deg)
{
    uint16_t phase = angle_deg % 120U;
    if(ui_fan_icon != NULL && phase != ui_fan_phase) {
        ui_fan_phase = phase;
        lv_obj_invalidate(ui_fan_icon);
    }
}
