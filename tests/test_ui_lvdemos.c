#include "lvdemos/ui_lvdemos.h"
#include "lvport_model.h"
#include "ui_bench.h"
#include "ui_demo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); exit(1); } } while (0)

static uint32_t test_tick;
static uint16_t test_band[240 * 34];
static uint16_t test_frame[240 * 240];
static int test_capture;

static uint32_t test_now(void)
{
    return test_tick;
}

static void test_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    if (test_capture) {
        int32_t width = lv_area_get_width(area);
        for (int32_t y = area->y1; y <= area->y2; ++y) {
            memcpy(&test_frame[y * 240 + area->x1], pixels + (y - area->y1) * width * 2, (size_t)width * 2);
        }
    }
    lv_display_flush_ready(display);
}

/* The music scene writes pixels itself: both RGB565 byte orders must show the same picture. */
static void test_music_picture(lv_display_t *display, lv_color_format_t format, uint16_t *out)
{
    lv_display_set_color_format(display, format);
    ui_lvdemos_create(display, UI_LVDEMOS_MUSIC);
    test_capture = 1;
    for (unsigned frame = 0; frame < 150; ++frame) {
        test_tick += 16;
        lv_timer_handler();
    }
    test_capture = 0;
    memcpy(out, test_frame, sizeof(test_frame));
    ui_bench_create(display, UI_BENCH_FAN);
}

static unsigned test_timer_count(void)
{
    unsigned count = 0;
    for (lv_timer_t *timer = lv_timer_get_next(NULL); timer; timer = lv_timer_get_next(timer)) { ++count; }
    return count;
}

int main(void)
{
    static const char *const commands[] = {"LV SCENE Widgets", "LV SCENE benchmark", "LV SCENE MUSIC", "LV SCENE Stress"};
    lvport_request_t request;
    CHECK(lvport_parse("LV DEMO RESULT", &request) == 1 && request.operation == LVPORT_DEMO_RESULT);
    CHECK(lvport_parse("LV SCENE missing", &request) < 0);

    lv_init();
    lv_tick_set_cb(test_now);
    lv_display_t *display = lv_display_create(240, 240);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
    lv_display_set_buffers(display, test_band, NULL, sizeof(test_band), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, test_flush);
    lv_sysmon_hide_performance(display);
    lv_sysmon_performance_pause(display);
    lv_sysmon_hide_memory(display);
    ui_demo_set_profile(UI_DEMO_LIVE);
    ui_bench_create(display, UI_BENCH_FAN);
    unsigned timers = test_timer_count();
    uint32_t events = lv_display_get_event_count(display);

    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        CHECK(lvport_parse(commands[i], &request) == 1 && request.operation == LVPORT_SCENE);
        ui_lvdemos_scene_t scene = (ui_lvdemos_scene_t)(request.value - LVPORT_LVDEMOS_OFFSET);
        CHECK((unsigned)scene == i + 1);
        ui_lvdemos_create(display, scene);
        unsigned steps = scene == UI_LVDEMOS_BENCHMARK ? 1130 : 90;
        for (unsigned frame = 0; frame < steps; ++frame) {
            test_tick += 16;
            lv_timer_handler();
        }
        if (scene == UI_LVDEMOS_BENCHMARK) {
            char result[192];
            ui_lvdemos_benchmark_result(result, sizeof(result));
            CHECK(strstr(result, "loops=1") && !strstr(result, "pending"));
        }
        CHECK(lvport_parse("LV SCENE fan", &request) == 1 && request.value == UI_BENCH_FAN);
        ui_bench_create(display, UI_BENCH_FAN);
        CHECK(lv_anim_count_running() == 0);
        CHECK(test_timer_count() == timers);
        /* The first round trip settles LVGL's own display listeners; later ones must not add any. */
        if (i == 0) { events = lv_display_get_event_count(display); }
        CHECK(lv_display_get_event_count(display) == events);
    }
    static uint16_t native[240 * 240], swapped[240 * 240];
    test_music_picture(display, LV_COLOR_FORMAT_RGB565, native);
    test_music_picture(display, LV_COLOR_FORMAT_RGB565_SWAPPED, swapped);
    unsigned bars = 0, hub = 0;
    for (unsigned i = 0; i < 240U * 240U; ++i) {
        CHECK(swapped[i] == (uint16_t)((native[i] << 8) | (native[i] >> 8)));
        /* Bar colors run from 0x6379dd to 0xf595c4: a red field of at least 12/31, which the background and the hub (<= 3) never reach. */
        bars += (native[i] >> 11) >= 0x0c;
        hub += native[i] == 0x1926;
    }
    CHECK(native[133 * 240 + 100] == 0x1926 && native[133 * 240 + 140] == 0x1926);
    /* The disc is a circle of radius 44 (about 6,000 px) under a label; bars add hundreds more. */
    CHECK(hub > 5000 && hub < 6200 && bars > 1500);
    lv_display_delete(display);
    return 0;
}
