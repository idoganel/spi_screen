#ifndef UI_BENCH_H
#define UI_BENCH_H
#include "lvgl.h"
typedef enum { UI_BENCH_FAN, UI_BENCH_FULL } ui_bench_kind_t;
void ui_bench_create(lv_display_t *disp, ui_bench_kind_t kind);
void ui_bench_step(uint32_t now_ms);
#endif
