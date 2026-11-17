#include "ui_bench.h"
#include "ui_demo.h"
#include "ui_fan.h"

static ui_bench_kind_t ui_bench_kind;
static lv_obj_t *ui_bench_screen;
static lv_obj_t *ui_bench_bars[6];

void ui_bench_create(lv_display_t *disp, ui_bench_kind_t kind)
{
    ui_bench_kind = kind;
    ui_bench_screen = lv_display_get_screen_active(disp);
    if(kind == UI_BENCH_FAN) {
        ui_fan_create(disp);
        return;
    }
    lv_obj_clean(ui_bench_screen);
    lv_obj_remove_style_all(ui_bench_screen);
    lv_obj_set_scrollable(ui_bench_screen, false);
    lv_obj_set_style_bg_opa(ui_bench_screen, LV_OPA_COVER, 0);
    for(int32_t i = 0; i < 6; ++i) {
        ui_bench_bars[i] = lv_obj_create(ui_bench_screen);
        lv_obj_remove_style_all(ui_bench_bars[i]);
        lv_obj_set_pos(ui_bench_bars[i], 0, i * 40);
        lv_obj_set_size(ui_bench_bars[i], 240, 40);
        lv_obj_set_style_bg_opa(ui_bench_bars[i], LV_OPA_COVER, 0);
    }
}

void ui_bench_step(uint32_t now_ms)
{
    if(ui_bench_kind == UI_BENCH_FAN) {
        ui_demo_step(now_ms);
        return;
    }
    for(uint32_t i = 0; i < 6; ++i) {
        uint32_t phase = (now_ms / 16U + i * 37U) % 256U;
        lv_obj_set_style_bg_color(ui_bench_bars[i],
            lv_color_make((uint8_t)phase, (uint8_t)(255U - phase), (uint8_t)(i * 40U)), 0);
    }
    /* Force one full-screen invalidation, including frames with quantized colours. */
    lv_obj_invalidate(ui_bench_screen);
}
