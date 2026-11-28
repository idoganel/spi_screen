#include "lvport_model.h"
#include "lcd_buffers.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
int main(void)
{
    lvport_request_t r;
    lvport_summary_t s;
    lvport_counts_t c = {3200000, 1600000, 800000, 8000000, 80, 1152000, 10};
    CHECK(lcd_buffers_get(LCD_BUFFERS_LVGL, 0, 0) == NULL);
    CHECK(lcd_buffers_claim(LCD_BUFFERS_NONE) == -1);
    CHECK(lcd_buffers_claim(LCD_BUFFERS_LVGL) == 0);
    CHECK(lcd_buffers_claim(LCD_BUFFERS_BENCH) == -1);
    uint16_t *dtcm = lcd_buffers_get(LCD_BUFFERS_LVGL, 0, 0);
    CHECK(dtcm && dtcm != lcd_buffers_get(LCD_BUFFERS_LVGL, 0, 1));
    CHECK(dtcm != lcd_buffers_get(LCD_BUFFERS_LVGL, 1, 0));
    CHECK(lcd_buffers_get(LCD_BUFFERS_LVGL, 0, 2) == NULL);
    lcd_buffers_release(LCD_BUFFERS_BENCH);
    CHECK(lcd_buffers_claim(LCD_BUFFERS_BENCH) == -1);
    lcd_buffers_release(LCD_BUFFERS_LVGL);
    CHECK(lcd_buffers_claim(LCD_BUFFERS_BENCH) == 0);
    CHECK(lcd_buffers_get(LCD_BUFFERS_BENCH, 0, 0) == dtcm);
    CHECK(lcd_buffers_get(LCD_BUFFERS_LVGL, 0, 0) == NULL);
    lcd_buffers_release(LCD_BUFFERS_BENCH);
    CHECK(lvport_parse(" lv mode DtCm8S ", &r) == 1 && r.operation == LVPORT_MODE && r.value == 0);
    CHECK(lvport_parse("LV MODE dtcm8c", &r) == 1 && r.value == 1);
    CHECK(lvport_parse("LV MODE dmem16", &r) == 1 && r.value == 2);
    CHECK(lvport_modes[0].swapped && !lvport_modes[0].native && !lvport_modes[0].dmem);
    CHECK(lvport_modes[1].swap && !lvport_modes[1].native);
    CHECK(lvport_modes[2].native && lvport_modes[2].dmem && !lvport_modes[2].swap);
    CHECK(lvport_parse("LV BENCH", &r) == 1 && r.value == 5);
    CHECK(lvport_parse("lv prof", &r) == 1 && r.operation == LVPORT_PROF && r.value == 5);
    CHECK(lvport_parse("LV PROF 60", &r) == 1 && r.operation == LVPORT_PROF && r.value == 60);
    CHECK(lvport_parse("LV PROF 0", &r) == -1);
    CHECK(lvport_parse("LV PROF 61", &r) == -1);
    CHECK(lvport_parse("LV PROF 99999999999999", &r) == -1);
    CHECK(lvport_parse("LV PROF -1", &r) == -1);
    CHECK(lvport_parse("LV PROF 1 extra", &r) == -1);
    CHECK(lvport_parse("LV DEMO realistic", &r) == 1 && r.operation == LVPORT_DEMO && r.value == 1);
    CHECK(lvport_parse("LV DEMO sweep", &r) == 1 && r.operation == LVPORT_DEMO && r.value == 0);
    CHECK(lvport_parse("LV DEMO bad", &r) == -1);
    CHECK(lvport_parse("LV DEMO off", &r) == 1 && r.operation == LVPORT_DEMO && r.value == 2);
    CHECK(lvport_parse("lv demo LIVE", &r) == 1 && r.operation == LVPORT_DEMO && r.value == 3);
    CHECK(lvport_parse("LV DEMO live extra", &r) == -1);
    CHECK(lvport_parse("LV DEMO sweep extra", &r) == -1);
    CHECK(lvport_parse("LV BENCH 60", &r) == 1 && r.value == 60);
    CHECK(lvport_parse("LV BENCH 0", &r) == -1);
    CHECK(lvport_parse("LV BENCH 61", &r) == -1);
    CHECK(lvport_parse("LV BENCH 999999999999999", &r) == -1);
    CHECK(lvport_parse("LV BENCH -1", &r) == -1);
    CHECK(lvport_parse("LV MODE dmem16 extra", &r) == -1);
    CHECK(lvport_parse("LV STATS extra", &r) == -1);
    CHECK(lvport_parse("LV SCENE full", &r) == 1 && r.value == 1);
    CHECK(lvport_parse("lv scene app", &r) == 1 && r.operation == LVPORT_SCENE && r.value == 3);
    CHECK(lvport_parse("app", &r) == 1 && r.operation == LVPORT_APP);
    CHECK(lvport_parse("APP", &r) == 1 && r.operation == LVPORT_APP);
    CHECK(lvport_parse("APP now", &r) == 0);
    CHECK(lvport_parse("LV PERF 1", &r) == 1 && r.value == 1);
    CHECK(lvport_parse("LV PERF 2", &r) == -1);
    CHECK(lvport_parse("LV MEM 1", &r) == 1 && r.operation == LVPORT_MEM && r.value == 1);
    CHECK(lvport_parse("LV MEM 0", &r) == 1 && r.operation == LVPORT_MEM && r.value == 0);
    CHECK(lvport_parse("LV MEM 2", &r) == -1);
    CHECK(lvport_parse("LV MEM 0 extra", &r) == -1);
    CHECK(lvport_parse("LV PAUSE", &r) == 1 && r.operation == LVPORT_PAUSE);
    CHECK(lvport_parse("LV RESUME", &r) == 1 && r.operation == LVPORT_RESUME);
    CHECK(lvport_parse("LCD TEST", &r) == 0);
    CHECK(lvport_parse("", &r) == 0);
    lvport_summarize(&c, 1000, 160000000, &s);
    CHECK(s.fps_milli == 10000 && s.bands_milli == 8000 && s.bytes == 115200);
    CHECK(s.render_us == 2000 && s.wait_us == 1000 && s.swap_us == 500);
    CHECK(s.busy_permille == 50);
    c.frames = 0;
    lvport_summarize(&c, 0, 0, &s);
    CHECK(!s.fps_milli && !s.render_us && !s.bytes && !s.busy_permille);
    c.frames = 1; c.busy = UINT64_C(320000000);
    lvport_summarize(&c, 1000, 160000000, &s);
    CHECK(s.busy_permille == 1000);
    puts("LV mode contracts, command validation and stats math passed");
    return 0;
}
