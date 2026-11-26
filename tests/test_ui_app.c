#include "ui_app.h"
#include "ui_watch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)

/* ---- hook recorder: remembers the app state seen at every call ---- */
typedef enum { H_VSTART = 1, H_VSTOP, H_MEL_ON, H_MEL_OFF, H_SPEED0, H_SPEED33 = H_SPEED0 + 33,
               H_SPEED66 = H_SPEED0 + 66, H_SPEED100 = H_SPEED0 + 100, H_POW0 = 300, H_POW1 } hook_t;
static struct { int what; ui_state_t seen; } hooks_log[64];
static unsigned hooks_n;
static void log_hook(int what) { if(hooks_n < 64) { hooks_log[hooks_n].what = what; hooks_log[hooks_n].seen = ui_app_state(); ++hooks_n; } }
static void h_vstart(void *c) { (void)c; log_hook(H_VSTART); }
static void h_vstop(void *c) { (void)c; log_hook(H_VSTOP); }
static void h_mel(void *c, bool on) { (void)c; log_hook(on ? H_MEL_ON : H_MEL_OFF); }
static void h_speed(void *c, uint8_t pct) { (void)c; log_hook(H_SPEED0 + pct); }
static void h_power(void *c, int active) { (void)c; log_hook(active ? H_POW1 : H_POW0); }
static const ui_app_hooks_t test_hooks = {h_vstart, h_vstop, h_mel, h_speed, h_power, NULL};

/* ---- headless display with a full-frame RGB565 capture and render counters ---- */
static uint16_t bands[2][240 * 34];
static uint16_t frame[240 * 240];
static uint32_t now;
static unsigned flushes, renders;
static int32_t flush_min_x, flush_min_y, flush_max_x, flush_max_y;
static uint64_t flush_pixels;
static lv_display_t *display;
static uint32_t get_tick(void) { return now; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *src = (const uint16_t *)(const void *)px;
    int32_t w = a->x2 - a->x1 + 1;
    for(int32_t y = a->y1; y <= a->y2; ++y)
        memcpy(&frame[y * 240 + a->x1], src + (y - a->y1) * w, (size_t)w * 2U);
    ++flushes;
    flush_pixels += (uint64_t)w * (uint64_t)(a->y2 - a->y1 + 1);
    if(a->x1 < flush_min_x) flush_min_x = a->x1;
    if(a->y1 < flush_min_y) flush_min_y = a->y1;
    if(a->x2 > flush_max_x) flush_max_x = a->x2;
    if(a->y2 > flush_max_y) flush_max_y = a->y2;
    lv_display_flush_ready(d);
}
static void on_render(lv_event_t *e) { (void)e; ++renders; }
static void reset_flush_stats(void)
{
    flushes = renders = 0; flush_pixels = 0;
    flush_min_x = flush_min_y = 1000; flush_max_x = flush_max_y = -1;
}
static void render(void) { lv_timer_handler(); lv_refr_now(display); }
/* One 16 ms frame at the current time. */
static void frame_at(uint32_t t) { now = t; ui_app_tick(t); render(); }

static void fresh(void)
{
    hooks_n = 0;
    now = 0;
    ui_app_init(NULL, &test_hooks, 0);
    ui_app_set_time(12, 0, 0);
    ui_app_tick(0);
    render();
    hooks_n = 0;
}
static void press(uint8_t button, uint8_t kind, uint32_t t)
{
    ui_btn_event_t e = {button, kind};
    now = t;
    ui_app_event(e, t);
}
static void go_fan(uint32_t t) { press(UI_BTN_NAV, UI_PRESS_SHORT, t); frame_at(t + 200); CHECK(ui_app_state() == UI_STATE_FAN); hooks_n = 0; }
static void go_video(uint32_t t) { go_fan(t); press(UI_BTN_FUNC, UI_PRESS_SHORT, t + 300); CHECK(ui_app_state() == UI_STATE_VIDEO); hooks_n = 0; }

static void test_table(void)
{
    /* WATCH */
    static const struct { uint8_t b, k; } all[4] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    for(int i = 0; i < 4; ++i) {
        fresh();
        press(all[i].b, all[i].k, 100);
        if(i == 3) {
            CHECK(ui_app_state() == UI_STATE_WATCH && ui_app_melody());
            CHECK(hooks_n == 1 && hooks_log[0].what == H_MEL_ON);
        } else {
            CHECK(ui_app_state() == UI_STATE_FAN);
            CHECK(hooks_n == 1 && hooks_log[0].what == H_POW1);
        }
    }
    /* FAN */
    fresh(); go_fan(100);
    press(UI_BTN_NAV, UI_PRESS_SHORT, 1000);
    CHECK(ui_app_state() == UI_STATE_FAN && hooks_n == 1 && hooks_log[0].what == H_SPEED33);
    fresh(); go_fan(100);
    press(UI_BTN_NAV, UI_PRESS_LONG, 1000);
    CHECK(hooks_n == 1 && hooks_log[0].what == H_POW0 && hooks_log[0].seen == UI_STATE_FAN);
    CHECK(ui_app_state() == UI_STATE_WATCH);
    fresh(); go_fan(100);
    press(UI_BTN_FUNC, UI_PRESS_SHORT, 1000);
    CHECK(ui_app_state() == UI_STATE_VIDEO && hooks_n == 1 && hooks_log[0].what == H_VSTART);
    fresh(); go_fan(100);
    press(UI_BTN_FUNC, UI_PRESS_LONG, 1000);
    CHECK(ui_app_state() == UI_STATE_FAN && ui_app_melody() && hooks_n == 1 && hooks_log[0].what == H_MEL_ON);
    /* VIDEO */
    fresh(); go_video(100);
    press(UI_BTN_NAV, UI_PRESS_SHORT, 2000);
    CHECK(ui_app_state() == UI_STATE_FAN && hooks_n == 1 && hooks_log[0].what == H_VSTOP);
    fresh(); go_video(100);
    press(UI_BTN_NAV, UI_PRESS_LONG, 2000);
    CHECK(ui_app_state() == UI_STATE_WATCH);
    /* stop first, then power profile, both before the state flips */
    CHECK(hooks_n == 2 && hooks_log[0].what == H_VSTOP && hooks_log[1].what == H_POW0);
    CHECK(hooks_log[0].seen == UI_STATE_VIDEO && hooks_log[1].seen == UI_STATE_VIDEO);
    fresh(); go_video(100);
    press(UI_BTN_FUNC, UI_PRESS_SHORT, 2000);
    CHECK(ui_app_state() == UI_STATE_FAN && hooks_n == 1 && hooks_log[0].what == H_VSTOP);
    fresh(); go_video(100);
    press(UI_BTN_FUNC, UI_PRESS_LONG, 2000);
    CHECK(ui_app_state() == UI_STATE_VIDEO && ui_app_melody() && hooks_n == 1 && hooks_log[0].what == H_MEL_ON);
    /* Melody toggles back off in each state */
    press(UI_BTN_FUNC, UI_PRESS_LONG, 2100);
    CHECK(!ui_app_melody() && hooks_log[1].what == H_MEL_OFF);
    /* Video end on its own: no video_stop, back to FAN. Ignored outside VIDEO. */
    fresh(); go_video(100);
    ui_app_video_ended(5000);
    CHECK(ui_app_state() == UI_STATE_FAN && hooks_n == 0);
    ui_app_video_ended(5100);
    CHECK(ui_app_state() == UI_STATE_FAN && hooks_n == 0);
    fresh();
    ui_app_video_ended(100);
    CHECK(ui_app_state() == UI_STATE_WATCH && hooks_n == 0);
    /* Bad events are ignored and do not count as activity. */
    fresh(); go_fan(100);
    ui_btn_event_t bad = {7, 0};
    ui_app_event(bad, 5000);
    bad.button = UI_BTN_NAV; bad.kind = 9;
    ui_app_event(bad, 5000);
    CHECK(hooks_n == 0);
    ui_app_tick(100 + 200 + 15000);
    CHECK(ui_app_state() == UI_STATE_WATCH);
}

static void test_speed_wrap(void)
{
    static const int expect[] = {H_SPEED33, H_SPEED66, H_SPEED100, H_SPEED0, H_SPEED33};
    fresh(); go_fan(100);
    for(unsigned i = 0; i < 5; ++i) {
        press(UI_BTN_NAV, UI_PRESS_SHORT, 1000 + i * 100);
        CHECK(hooks_log[i].what == expect[i]);
    }
    CHECK(hooks_n == 5 && ui_app_state() == UI_STATE_FAN);
}

static void test_idle(void)
{
    fresh(); go_fan(0);      /* last event at t=0 */
    ui_app_tick(14900);
    CHECK(ui_app_state() == UI_STATE_FAN);
    ui_app_tick(15000);
    CHECK(ui_app_state() == UI_STATE_WATCH);
    CHECK(hooks_n == 1 && hooks_log[0].what == H_POW0 && hooks_log[0].seen == UI_STATE_FAN);
    /* any event restarts the 15 s */
    fresh(); go_fan(0);
    press(UI_BTN_NAV, UI_PRESS_SHORT, 10000);
    ui_app_tick(24900);
    CHECK(ui_app_state() == UI_STATE_FAN);
    ui_app_tick(25000);
    CHECK(ui_app_state() == UI_STATE_WATCH);
    fresh(); go_fan(0);
    press(UI_BTN_FUNC, UI_PRESS_LONG, 14000);   /* melody toggle also counts */
    ui_app_tick(28999);
    CHECK(ui_app_state() == UI_STATE_FAN);
    ui_app_tick(29000);
    CHECK(ui_app_state() == UI_STATE_WATCH);
    /* never in VIDEO, however long */
    fresh(); go_video(0);
    ui_app_tick(100000);
    CHECK(ui_app_state() == UI_STATE_VIDEO && hooks_n == 0);
    /* video end restarts the FAN idle window */
    ui_app_video_ended(100000);
    ui_app_tick(114900);
    CHECK(ui_app_state() == UI_STATE_FAN);
    ui_app_tick(115000);
    CHECK(ui_app_state() == UI_STATE_WATCH);
    /* WATCH has no timer at all */
    fresh();
    ui_app_tick(10000000);
    CHECK(ui_app_state() == UI_STATE_WATCH && hooks_n == 0);
}

static void test_transition_events(void)
{
    /* event while sliding WATCH->FAN: lands cleanly in FAN, hooks in order */
    fresh();
    press(UI_BTN_NAV, UI_PRESS_SHORT, 0);
    frame_at(16);
    press(UI_BTN_NAV, UI_PRESS_LONG, 32);     /* mid-slide: back to WATCH */
    CHECK(ui_app_state() == UI_STATE_WATCH);
    CHECK(hooks_n == 2 && hooks_log[0].what == H_POW1 && hooks_log[1].what == H_POW0);
    for(uint32_t t = 48; t < 300; t += 16) frame_at(t);
    CHECK(ui_app_state() == UI_STATE_WATCH);
    /* FUNC short in mid-slide to FAN starts video */
    fresh();
    press(UI_BTN_NAV, UI_PRESS_SHORT, 0);
    frame_at(16);
    press(UI_BTN_FUNC, UI_PRESS_SHORT, 32);
    CHECK(ui_app_state() == UI_STATE_VIDEO);
    CHECK(hooks_log[hooks_n - 1].what == H_VSTART && hooks_log[hooks_n - 1].seen == UI_STATE_FAN);
    /* slide FAN->WATCH then wake again */
    fresh(); go_fan(0);
    press(UI_BTN_NAV, UI_PRESS_LONG, 500);
    frame_at(516);
    press(UI_BTN_FUNC, UI_PRESS_SHORT, 520);
    CHECK(ui_app_state() == UI_STATE_FAN);
    for(uint32_t t = 536; t < 900; t += 16) frame_at(t);
    CHECK(ui_app_state() == UI_STATE_FAN);
}

static void test_time(void)
{
    uint8_t h, m, s;
    fresh();
    ui_app_set_time(23, 59, 59);
    ui_app_tick(0);
    ui_app_tick(999);
    ui_app_time(&h, &m, &s);
    CHECK(h == 23 && m == 59 && s == 59);
    ui_app_tick(1000);
    ui_app_time(&h, &m, &s);
    CHECK(h == 0 && m == 0 && s == 0);
    ui_app_tick(61000);
    ui_app_time(&h, &m, &s);
    CHECK(h == 0 && m == 1 && s == 0);
    ui_app_set_time(99, 99, 99);       /* clamps, never crashes */
    ui_app_time(&h, &m, &s);
    CHECK(h == 3 && m == 59 && s == 59);
    ui_watch_angles_t a;
    ui_watch_angles(12, 0, 0, &a);
    CHECK(a.hour == 0 && a.minute == 0 && a.second == 0);
    ui_watch_angles(3, 15, 30, &a);
    CHECK(a.hour == 97 && a.minute == 93 && a.second == 180);
    ui_watch_angles(23, 59, 59, &a);
    CHECK(a.hour == 359 && a.minute == 359 && a.second == 354);
}

/* ---- pixels ---- */
static uint16_t pixel_at(int32_t deg, int32_t r)
{
    int32_t x = 120 + (r * lv_trigo_sin((int16_t)deg)) / 32768;
    int32_t y = 120 - (r * lv_trigo_cos((int16_t)deg)) / 32768;
    return frame[y * 240 + x];
}
#define BG565 0x10C4U   /* 0x101b27 */
static bool is_bg(uint16_t p) { return p == BG565; }
static bool is_light(uint16_t p) { return ((p >> 11) & 31U) >= 24 && ((p >> 5) & 63U) >= 44 && (p & 31U) >= 24; }
static bool is_orange(uint16_t p) { return ((p >> 11) & 31U) >= 24 && ((p >> 5) & 63U) >= 28 && ((p >> 5) & 63U) <= 48 && (p & 31U) <= 16; }

static void watch_at(uint8_t h, uint8_t m, uint8_t s)
{
    fresh();
    ui_app_set_time(h, m, s);
    ui_app_tick(0);
    lv_obj_invalidate(lv_screen_active());
    render();
}

static void test_pixels(void)
{
    /* 12:00:00: all three hands stacked on 12; the orange second hand is drawn on top. */
    watch_at(12, 0, 0);
    CHECK(is_orange(pixel_at(0, 30)) && is_orange(pixel_at(0, 88)));
    CHECK(is_light(pixel_at(0, 110)));                             /* 12 o'clock tick */
    CHECK(is_bg(pixel_at(90, 40)) && is_bg(pixel_at(270, 40)) && is_bg(pixel_at(180, 40)));
    /* 12:00:09: hour and minute hands visible on their own, second hand at 54 degrees */
    watch_at(12, 0, 9);
    CHECK(is_light(pixel_at(0, 30)) && is_light(pixel_at(0, 70)) && is_bg(pixel_at(0, 90)));
    CHECK(is_orange(pixel_at(54, 80)));
    watch_at(3, 15, 30);
    CHECK(is_light(pixel_at(97, 40)));                             /* hour hand */
    CHECK(is_bg(pixel_at(97, 70)));                                /* ... too short to reach r=70 */
    CHECK(is_light(pixel_at(93, 70)));                             /* minute hand */
    CHECK(is_orange(pixel_at(180, 80)));                           /* second hand down */
    CHECK(is_bg(pixel_at(0, 40)) && is_bg(pixel_at(270, 50)));
    watch_at(23, 59, 59);
    CHECK(is_light(pixel_at(359, 40)) && is_light(pixel_at(359, 70)));
    CHECK(is_orange(pixel_at(354, 80)));
    CHECK(is_bg(pixel_at(180, 40)));
    /* melody dot */
    watch_at(12, 0, 15);
    CHECK(is_bg(pixel_at(180, 52)));
    press(UI_BTN_FUNC, UI_PRESS_LONG, 10);
    render();
    CHECK(!is_bg(pixel_at(180, 52)));
}

/* ---- redraw budget in WATCH ---- */
static void test_one_hz(void)
{
    fresh();
    ui_app_set_time(10, 10, 30);
    ui_app_tick(0);
    render();
    lv_display_add_event_cb(display, on_render, LV_EVENT_RENDER_START, NULL);
    reset_flush_stats();
    /* 10 simulated seconds at the platform's 16 ms LVGL period, ticks every frame */
    unsigned frames = 0;
    for(uint32_t t = 16; t <= 10000; t += 16) { frame_at(t); ++frames; }
    printf("watch 10 s: %u LVGL cycles, %u render events, %u flush bands, %llu px/s\n",
           frames, renders, flushes, (unsigned long long)(flush_pixels / 10));
    CHECK(renders >= 9 && renders <= 10);
    /* only hands' areas: the damage never spans the whole face and averages far below it */
    CHECK(flush_pixels / 10 < 240U * 240U / 4U);
    /* Seconds roll over inside LVGL's own clock, not via set_time: still once per second. */
    reset_flush_stats();
    for(uint32_t t = 10000; t <= 12000; t += 16) frame_at(t);
    CHECK(renders <= 3);
    /* idle WATCH between two seconds: nothing at all */
    reset_flush_stats();
    now = 20000; ui_app_tick(20000); render();
    unsigned before = renders;
    for(uint32_t t = 20016; t < 20900; t += 16) frame_at(t);
    CHECK(renders == before);
    lv_display_remove_event_cb_with_user_data(display, on_render, NULL);
}

static void test_mem(void)
{
    lv_mem_monitor_t before, after;
    lv_mem_monitor(&before);
    fresh();
    lv_mem_monitor(&after);
    printf("lvgl pool: total=%u used_now=%u max_used=%u (%u%%) used before app=%u\n",
           (unsigned)after.total_size, (unsigned)(after.total_size - after.free_size),
           (unsigned)after.max_used, after.used_pct, (unsigned)(before.total_size - before.free_size));
    CHECK(after.free_biggest_size > 8192);
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(get_tick);
    display = lv_display_create(240, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, bands[0], bands[1], sizeof(bands[0]), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_sysmon_hide_performance(display);
    lv_sysmon_hide_memory(display);
    lv_sysmon_performance_pause(display);
    fresh();
    CHECK(ui_app_state() == UI_STATE_WATCH);
    test_table();
    test_speed_wrap();
    test_idle();
    test_transition_events();
    test_time();
    test_pixels();
    test_one_hz();
    test_mem();
    lv_display_delete(display);
    puts("ui app: every table cell, idle, wrap, hook order, transitions, watch pixels, 1 Hz redraw passed");
    return 0;
}
