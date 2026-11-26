#include "ui_bench.h"
#include "ui_fan.h"
#include "ui_demo.h"
#include "ui_app.h"
#include "input_lvgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)
static uint16_t test_buffers[2][240 * 34];
static uint32_t test_tick;
static unsigned test_flushes;
static bool test_idle;
static input_queue_t test_queue;
int input_start(void) { return 0; }
bool input_read(input_event_t *event) { return input_queue_pop(&test_queue, event); }
bool input_inject(input_event_t event) { return input_queue_push(&test_queue, event); }
void input_report(char *out, size_t capacity) { snprintf(out, capacity, "INPUT TEST\n"); }
bool input_btn_pop(input_btn_event_t *e) { (void)e; return false; }
void ui_app_event(ui_btn_event_t e, uint32_t now_ms) { (void)e; (void)now_ms; }
static uint32_t test_get_tick(void) { return test_tick; }
static void test_key_event(lv_event_t *event) { ui_fan_key(lv_event_get_key(event)); }
static void test_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)pixels;
    if(test_idle) CHECK(area->x1 >= 100 && area->y1 >= 12 && area->x2 <= 139 && area->y2 <= 51);
    ++test_flushes;
    lv_display_flush_ready(display);
}
static void test_render(lv_display_t *display)
{
    ui_bench_step(test_tick);
    lv_timer_handler();
    lv_refr_now(display);
}
static void test_key(uint32_t key)
{
    CHECK(lv_group_send_data(ui_fan_group(), key) == LV_RESULT_OK);
}
int main(void)
{
    lv_init();
    lv_tick_set_cb(test_get_tick);
    lv_display_t *display = lv_display_create(240, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, test_buffers[0], test_buffers[1], sizeof(test_buffers[0]), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, test_flush);
    lv_obj_add_event_cb(lv_display_get_screen_active(display), test_key_event, LV_EVENT_KEY, NULL);
    lv_sysmon_hide_performance(display);
    lv_sysmon_hide_memory(display);
    lv_sysmon_performance_pause(display);
    ui_bench_create(display, UI_BENCH_FAN);
    CHECK(input_lvgl_start() == 0);
    test_render(display);
    CHECK(lv_group_get_obj_count(ui_fan_group()) == 3);
    test_key(LV_KEY_UP);
    CHECK(ui_fan_control()->speed_pct == 1 && ui_demo_get_profile() == UI_DEMO_OFF);
    test_key(LV_KEY_DOWN);
    CHECK(ui_fan_control()->speed_pct == 0);
    test_key(LV_KEY_ENTER);
    CHECK(ui_fan_control()->focus == UI_CTRL_MODE);
    test_key(LV_KEY_LEFT);
    CHECK(ui_fan_control()->mode == 3);
    test_key(LV_KEY_ENTER);
    test_key(LV_KEY_RIGHT);
    CHECK(ui_fan_control()->focus == UI_CTRL_HEAT && ui_fan_control()->heat_level == 1);
    test_key(LV_KEY_ENTER);
    ui_fan_input(50, false);
    ui_ctrl_t saved = *ui_fan_control();
    char report[256];
    input_lvgl_execute((input_event_t){30, false}, false, report, sizeof(report));
    CHECK(ui_fan_control()->speed_pct == 80 && strstr(report, "STATE speed=80") != NULL);
    input_lvgl_execute((input_event_t){0, false}, true, report, sizeof(report));
    CHECK(ui_fan_control()->speed_pct == 80);
    ui_fan_set_control(&saved);
    CHECK(ui_fan_control()->speed_pct == 50);
    test_render(display);
    test_idle = true;
    test_flushes = 0;
    for(test_tick = 16; test_tick <= 1600; test_tick += 16) test_render(display);
    CHECK(test_flushes > 0);
    test_idle = false;
    ui_fan_input(-100, false);
    test_render(display);
    test_flushes = 0;
    for(unsigned i = 0; i < 100; ++i) { test_tick += 16; test_render(display); }
    CHECK(test_flushes == 0);
    for(unsigned i = 0; i < 20; ++i) {
        ui_bench_create(display, UI_BENCH_FULL);
        CHECK(lv_group_get_obj_count(ui_fan_group()) == 0);
        ui_bench_create(display, UI_BENCH_FAN);
        CHECK(lv_group_get_obj_count(ui_fan_group()) == 3);
        test_key(LV_KEY_ENTER);
    }
    lv_display_delete(display);
    puts("group keys, click order, demo takeover, idle icon-only damage, stopped fan and scene recreation passed");
    return 0;
}
