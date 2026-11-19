#include "ui_assets.h"
#include <stdio.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static uint32_t ui_test_tick, ui_test_calls, ui_test_frame;
static uint32_t ui_test_clock(void) { return ui_test_tick; }
static int ui_test_provide(void *context, uint32_t frame)
{
    (void)context;
    ++ui_test_calls; ui_test_frame = frame;
    return 1;
}
static void ui_test_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area; (void)pixels;
    lv_display_flush_ready(display);
}
int main(void)
{
    static uint8_t bands[16320], pixels[8];
    lv_init();
    lv_tick_set_cb(ui_test_clock);
    lv_display_t *display = lv_display_create(240, 240);
    CHECK(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, bands, NULL, sizeof(bands), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, ui_test_flush);
    lv_sysmon_hide_performance(display); lv_sysmon_performance_pause(display);
    lv_sysmon_hide_memory(display);
    ui_assets_source_t source = {0};
    source.id = "timer"; source.frames = 90; source.fps_num = 30; source.fps_den = 1;
    source.provide = ui_test_provide;
    source.animation.header.magic = LV_IMAGE_HEADER_MAGIC;
    source.animation.header.cf = LV_COLOR_FORMAT_RGB565;
    source.animation.header.w = 2; source.animation.header.h = 2; source.animation.header.stride = 4;
    source.animation.data = pixels; source.animation.data_size = sizeof(pixels);
    CHECK(!ui_assets_create(display, &source));
    for (ui_test_tick = 0; ui_test_tick <= 992; ui_test_tick += 16) {
        lv_timer_handler(); lv_refr_now(display);
    }
    CHECK(ui_test_calls == 30 && ui_test_frame == 29);
    /* A late callback chooses an independent frame without replaying all missed images. */
    ui_test_tick = 2100; lv_timer_handler(); lv_refr_now(display);
    CHECK(ui_test_calls == 31 && ui_test_frame == 63);
    ui_assets_stop();
    ui_test_tick = 2200; lv_timer_handler(); lv_refr_now(display);
    CHECK(ui_test_calls == 31);
    lv_display_delete(display);
    puts("ui assets PASS: rational timer cadence, late frame selection, timer ownership");
    return 0;
}
