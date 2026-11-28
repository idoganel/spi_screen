#include "ui_app.h"
#include "ui_demo.h"
#include "ui_fan.h"
#include "ui_watch.h"
#include <string.h>

#define UI_APP_BG 0x101b27
#define UI_APP_TEXT 0xe8f2f7
#define UI_APP_DIM 0x56697a
#define UI_APP_TEAL 0x50dcca
#define UI_APP_SIZE 240
#define UI_APP_SPEEDS 4U

static const uint8_t ui_app_speed_steps[UI_APP_SPEEDS] = {0, 33, 66, 100};

static ui_app_hooks_t ui_app_hooks;
static ui_state_t ui_app_cur;
static bool ui_app_melody_on;
static uint32_t ui_app_last_event_ms;
static uint32_t ui_app_now_ms;
static uint32_t ui_app_clock_sec;   /* time of day at ui_app_clock_base */
static uint32_t ui_app_clock_base;
static bool ui_app_sliding;
static int ui_app_slide_dir;        /* +1 WATCH to FAN, -1 FAN to WATCH */
static uint32_t ui_app_slide_t0;
static uint16_t ui_app_rpm;
static lv_obj_t *ui_app_watch, *ui_app_fan, *ui_app_video;
static lv_obj_t *ui_app_rpm_label, *ui_app_mel_label;

#ifdef LV_CONF_LVDEMOS
static void ui_app_fan_deleted(lv_event_t *event)
{
    (void)event;
    /* The input task can keep queueing app gestures after a display scene change. */
    ui_app_fan = NULL;
}
#endif

static lv_obj_t *ui_app_root(lv_obj_t *parent)
{
    lv_obj_t *root = lv_obj_create(parent);
    lv_obj_remove_style_all(root);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_set_size(root, UI_APP_SIZE, UI_APP_SIZE);
    lv_obj_set_style_bg_color(root, lv_color_hex(UI_APP_BG), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(root, false);
    lv_obj_set_clickable(root, false);
    return root;
}

static lv_obj_t *ui_app_text(lv_obj_t *parent, const lv_font_t *font, uint32_t color,
                             lv_align_t align, int32_t x, int32_t y)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_align(label, align, x, y);
    return label;
}

static void ui_app_play_icon(lv_event_t *event)
{
    lv_area_t box;
    lv_obj_get_coords(lv_event_get_target_obj(event), &box);
    lv_draw_triangle_dsc_t tri;
    lv_draw_triangle_dsc_init(&tri);
    tri.color = lv_color_hex(UI_APP_TEAL);
    tri.opa = LV_OPA_COVER;
    tri.p[0].x = box.x1;      tri.p[0].y = box.y1;
    tri.p[1].x = box.x1;      tri.p[1].y = box.y2;
    tri.p[2].x = box.x2;      tri.p[2].y = (box.y1 + box.y2) / 2;
    lv_draw_triangle(lv_event_get_layer(event), &tri);
}

static void ui_app_fan_labels(void)
{
    lv_label_set_text_fmt(ui_app_rpm_label, "%u RPM", (unsigned)ui_app_rpm);
    lv_label_set_text(ui_app_mel_label, ui_app_melody_on ? "MEL ON" : "MEL OFF");
    lv_obj_set_style_text_color(ui_app_mel_label,
        lv_color_hex(ui_app_melody_on ? UI_APP_TEAL : UI_APP_DIM), 0);
}

static void ui_app_clock_advance(uint32_t now_ms)
{
    int32_t diff = (int32_t)(now_ms - ui_app_clock_base);
    if(diff < 1000) return;
    uint32_t whole = (uint32_t)diff / 1000U;
    ui_app_clock_sec = (ui_app_clock_sec + whole) % 86400U;
    ui_app_clock_base += whole * 1000U;
}

static void ui_app_push_time(void)
{
    uint32_t s = ui_app_clock_sec;
    ui_watch_set_time((uint8_t)(s / 3600U), (uint8_t)(s / 60U % 60U), (uint8_t)(s % 60U));
}

/* Geometry and visibility for the current state, without animation. */
static void ui_app_settle(void)
{
    lv_obj_set_x(ui_app_fan, 0);
    if(ui_app_cur == UI_STATE_WATCH) ui_app_push_time();
    ui_app_sliding = false;
    if(ui_app_cur == UI_STATE_WATCH) lv_obj_set_hidden(ui_app_watch, false);
    else lv_obj_set_hidden(ui_app_watch, true);
    if(ui_app_cur == UI_STATE_FAN) lv_obj_set_hidden(ui_app_fan, false);
    else lv_obj_set_hidden(ui_app_fan, true);
    if(ui_app_cur == UI_STATE_VIDEO) lv_obj_set_hidden(ui_app_video, false);
    else lv_obj_set_hidden(ui_app_video, true);
}

static void ui_app_slide_to(uint32_t elapsed_ms)
{
    /* Ease-out in permille, integer only. */
    uint32_t p = elapsed_ms >= UI_APP_SLIDE_MS ? 1000U : elapsed_ms * 1000U / UI_APP_SLIDE_MS;
    uint32_t eased = p * (2000U - p) / 1000U;
    int32_t off = (int32_t)((uint32_t)UI_APP_SIZE * (1000U - eased) / 1000U);
    lv_obj_set_x(ui_app_fan, ui_app_slide_dir > 0 ? off : UI_APP_SIZE - off);
}

static void ui_app_go(ui_state_t next, uint32_t now_ms, bool video_ended, bool animate)
{
    ui_state_t prev = ui_app_cur;
    /* An event during a slide snaps it to its end first, so state and screens never disagree. */
    if(ui_app_sliding) ui_app_settle();
    /* Hooks first, screens after. */
    if(prev == UI_STATE_VIDEO && !video_ended && ui_app_hooks.video_stop) ui_app_hooks.video_stop(ui_app_hooks.ctx);
    if(next == UI_STATE_WATCH && prev != UI_STATE_WATCH && ui_app_hooks.power_profile)
        ui_app_hooks.power_profile(ui_app_hooks.ctx, 0);
    if(prev == UI_STATE_WATCH && next != UI_STATE_WATCH && ui_app_hooks.power_profile)
        ui_app_hooks.power_profile(ui_app_hooks.ctx, 1);
    if(next == UI_STATE_VIDEO && prev != UI_STATE_VIDEO && ui_app_hooks.video_start)
        ui_app_hooks.video_start(ui_app_hooks.ctx);
    ui_app_cur = next;
    ui_app_last_event_ms = now_ms;
    ui_app_settle();
    if(next == UI_STATE_FAN && prev != UI_STATE_FAN) ui_demo_step(now_ms);
    if(animate && ((prev == UI_STATE_WATCH && next == UI_STATE_FAN) ||
                   (prev == UI_STATE_FAN && next == UI_STATE_WATCH))) {
        ui_app_slide_dir = next == UI_STATE_FAN ? 1 : -1;
        ui_app_slide_t0 = now_ms;
        ui_app_sliding = true;
        /* Both screens are visible while sliding; the fan is on top. */
        lv_obj_set_hidden(ui_app_watch, false);
        lv_obj_set_hidden(ui_app_fan, false);
        ui_app_slide_to(0);
    }
}

static void ui_app_set_melody(bool on)
{
    ui_app_melody_on = on;
    if(ui_app_hooks.melody_set) ui_app_hooks.melody_set(ui_app_hooks.ctx, on);
    ui_watch_set_melody(on);
    ui_app_fan_labels();
}

static void ui_app_next_speed(void)
{
    uint8_t current = ui_fan_control()->speed_pct, next = ui_app_speed_steps[0];
    for(unsigned i = 1; i < UI_APP_SPEEDS; ++i) {
        if(current < ui_app_speed_steps[i]) { next = ui_app_speed_steps[i]; break; }
    }
    ui_ctrl_t ctrl = *ui_fan_control();
    ctrl.speed_pct = next;
    ui_fan_set_control(&ctrl);
    if(ui_app_hooks.fan_set_speed) ui_app_hooks.fan_set_speed(ui_app_hooks.ctx, next);
}

void ui_app_init(lv_obj_t *parent, const ui_app_hooks_t *hooks, uint32_t now_ms)
{
    memset(&ui_app_hooks, 0, sizeof(ui_app_hooks));
    if(hooks) ui_app_hooks = *hooks;
    if(parent == NULL) parent = lv_screen_active();
    lv_obj_clean(parent);
    lv_obj_set_style_bg_color(parent, lv_color_hex(UI_APP_BG), 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(parent, false);

    /* Creation order is the z-order: the fan slides over the watch. */
    ui_app_video = ui_app_root(parent);
    ui_app_text(ui_app_video, &lv_font_montserrat_48, UI_APP_TEXT, LV_ALIGN_TOP_MID, 0, 40);
    lv_label_set_text(lv_obj_get_child(ui_app_video, 0), "VIDEO");
    ui_app_text(ui_app_video, &lv_font_montserrat_20, UI_APP_DIM, LV_ALIGN_TOP_MID, 0, 150);
    lv_label_set_text(lv_obj_get_child(ui_app_video, 1), "playing (placeholder)");
    ui_app_text(ui_app_video, &lv_font_montserrat_14, UI_APP_DIM, LV_ALIGN_TOP_MID, 0, 184);
    lv_label_set_text(lv_obj_get_child(ui_app_video, 2), "any button: stop\nNAV hold: watch");
    lv_obj_set_style_text_align(lv_obj_get_child(ui_app_video, 2), LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *icon = lv_obj_create(ui_app_video);
    lv_obj_remove_style_all(icon);
    lv_obj_set_pos(icon, 106, 104);
    lv_obj_set_size(icon, 30, 34);
    lv_obj_add_event_cb(icon, ui_app_play_icon, LV_EVENT_DRAW_MAIN, NULL);

    ui_app_watch = ui_app_root(parent);
    ui_watch_create(ui_app_watch);

    ui_demo_set_profile(UI_DEMO_OFF);
    ui_app_fan = ui_app_root(parent);
    ui_fan_create_in(ui_app_fan);
#ifdef LV_CONF_LVDEMOS
    lv_obj_add_event_cb(ui_app_fan, ui_app_fan_deleted, LV_EVENT_DELETE, NULL);
#endif
    /* ui_fan_create_in strips the root's local styles, size and position included. */
    lv_obj_set_pos(ui_app_fan, 0, 0);
    lv_obj_set_size(ui_app_fan, UI_APP_SIZE, UI_APP_SIZE);
    ui_ctrl_t ctrl = {0, 0, 0, UI_CTRL_SPEED};
    ui_fan_set_control(&ctrl);
    ui_app_rpm_label = ui_app_text(ui_app_fan, &lv_font_montserrat_14, UI_APP_TEXT, LV_ALIGN_TOP_MID, -38, 219);
    ui_app_mel_label = ui_app_text(ui_app_fan, &lv_font_montserrat_14, UI_APP_DIM, LV_ALIGN_TOP_MID, 48, 219);

    ui_app_cur = UI_STATE_WATCH;
    ui_app_melody_on = false;
    ui_app_rpm = 0;
    ui_app_sliding = false;
    ui_app_now_ms = now_ms;
    ui_app_last_event_ms = now_ms;
    ui_app_clock_sec = 0;
    ui_app_clock_base = now_ms;
    ui_watch_set_melody(false);
    ui_app_fan_labels();
    ui_app_settle();
}

void ui_app_event(ui_btn_event_t e, uint32_t now_ms)
{
    if(ui_app_fan == NULL) return;   /* not initialised: firmware still on the plain fan scene */
    bool nav = e.button == UI_BTN_NAV, func = e.button == UI_BTN_FUNC;
    bool is_long = e.kind == UI_PRESS_LONG;
    if(!nav && !func) return;
    if(e.kind != UI_PRESS_SHORT && !is_long) return;
    ui_app_now_ms = now_ms;
    ui_app_clock_advance(now_ms);
    /* Every valid event is activity, including ones that change nothing. */
    ui_app_last_event_ms = now_ms;
    switch(ui_app_cur) {
    case UI_STATE_WATCH:
        if(func && is_long) ui_app_set_melody(!ui_app_melody_on);
        else ui_app_go(UI_STATE_FAN, now_ms, false, true);
        break;
    case UI_STATE_FAN:
        if(is_long) {
            if(nav) ui_app_go(UI_STATE_WATCH, now_ms, false, true);
            else ui_app_set_melody(!ui_app_melody_on);
        }
        else if(nav) ui_app_next_speed();
        else ui_app_go(UI_STATE_VIDEO, now_ms, false, false);
        break;
    case UI_STATE_VIDEO:
        if(func && is_long) ui_app_set_melody(!ui_app_melody_on);
        else if(nav && is_long) ui_app_go(UI_STATE_WATCH, now_ms, false, false);
        else ui_app_go(UI_STATE_FAN, now_ms, false, false);
        break;
    }
}

void ui_app_video_ended(uint32_t now_ms)
{
    if(ui_app_fan == NULL) return;
    ui_app_now_ms = now_ms;
    ui_app_clock_advance(now_ms);
    if(ui_app_cur == UI_STATE_VIDEO) ui_app_go(UI_STATE_FAN, now_ms, true, false);
}

void ui_app_start_in(ui_state_t state, uint32_t now_ms)
{
    ui_app_now_ms = now_ms;
    if(state == ui_app_cur) return;
    ui_app_go(state, now_ms, false, false);
}

void ui_app_set_rpm(uint16_t rpm)
{
    if(rpm == ui_app_rpm) return;
    ui_app_rpm = rpm;
    if(ui_app_rpm_label) lv_label_set_text_fmt(ui_app_rpm_label, "%u RPM", (unsigned)rpm);
}

void ui_app_set_time(uint8_t h, uint8_t m, uint8_t s)
{
    if(m > 59) m = 59;
    if(s > 59) s = 59;
    ui_app_clock_sec = (uint32_t)(h % 24U) * 3600U + (uint32_t)m * 60U + s;
    ui_app_clock_base = ui_app_now_ms;
    if(ui_app_cur == UI_STATE_WATCH || ui_app_sliding) ui_app_push_time();
}

void ui_app_tick(uint32_t now_ms)
{
    if(ui_app_fan == NULL) return;
    ui_app_now_ms = now_ms;
    ui_app_clock_advance(now_ms);
    if(ui_app_cur == UI_STATE_WATCH || ui_app_sliding) ui_app_push_time();
    if(ui_app_sliding) {
        uint32_t elapsed = now_ms - ui_app_slide_t0;
        if(elapsed >= UI_APP_SLIDE_MS) ui_app_settle();
        else ui_app_slide_to(elapsed);
    }
    if(ui_app_cur == UI_STATE_FAN) {
        if(now_ms - ui_app_last_event_ms >= UI_APP_IDLE_MS) ui_app_go(UI_STATE_WATCH, now_ms, false, true);
        else ui_demo_step(now_ms);
    }
}

ui_state_t ui_app_state(void) { return ui_app_cur; }
bool ui_app_melody(void) { return ui_app_melody_on; }

void ui_app_time(uint8_t *h, uint8_t *m, uint8_t *s)
{
    uint32_t t = ui_app_clock_sec;
    *h = (uint8_t)(t / 3600U); *m = (uint8_t)(t / 60U % 60U); *s = (uint8_t)(t % 60U);
}
