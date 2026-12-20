#include "ui_bench.h"
#include "ui_fan.h"
#include "ui_demo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)

static uint16_t test_buffers[2][240 * 34];
static uint32_t test_tick;
static lv_display_t *test_display;
static unsigned test_commands;
static uint8_t test_last_command;
static unsigned test_arc_draws;

static void test_count_arc(lv_event_t *event)
{
    (void)event;
    ++test_arc_draws;
}

static uint32_t test_get_tick(void) { return test_tick; }
static void test_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area; (void)pixels;
    lv_display_flush_ready(display);
}
static void test_command(uint8_t pct) { ++test_commands; test_last_command = pct; }
static void test_render(void)
{
    ui_bench_step(test_tick);
    lv_timer_handler();
    lv_refr_now(test_display);
}

/* The screen is arc, content island, icon; the labels live in the island. */
static bool test_shows(const char *text)
{
    lv_obj_t *content = lv_obj_get_child(lv_display_get_screen_active(test_display), 1);
    for(uint32_t i = 0; i < lv_obj_get_child_count(content); ++i) {
        lv_obj_t *child = lv_obj_get_child(content, (int32_t)i);
        if(lv_obj_check_type(child, &lv_label_class) && strcmp(lv_label_get_text(child), text) == 0) return true;
    }
    return false;
}
static int32_t test_arc(void)
{
    return lv_arc_get_value(lv_obj_get_child(lv_display_get_screen_active(test_display), 0));
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(test_get_tick);
    test_display = lv_display_create(240, 240);
    lv_display_set_color_format(test_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(test_display, test_buffers[0], test_buffers[1], sizeof(test_buffers[0]),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(test_display, test_flush);
    lv_sysmon_hide_performance(test_display);
    lv_sysmon_hide_memory(test_display);
    lv_sysmon_performance_pause(test_display);

    ui_demo_set_profile(UI_DEMO_LIVE);
    ui_fan_set_speed_cb(test_command);
    ui_bench_create(test_display, UI_BENCH_FAN);
    test_render();
    CHECK(strcmp(ui_demo_name(), "live") == 0);
    /* No fan data yet: zero RPM, zero duty, no temperature. */
    CHECK(test_shows("0") && test_shows("RPM  PWM 0%") && test_shows("--.- C"));
    CHECK(!test_shows("FAN SPEED %") && !test_shows("22.0 C"));

    /* A user change: the callback gets the new duty once, the profile stays live and
     * the big number still shows the measurement. */
    ui_fan_input(5, false);
    CHECK(test_commands == 1 && test_last_command == 5);
    CHECK(ui_demo_get_profile() == UI_DEMO_LIVE && ui_fan_control()->speed_pct == 5);
    CHECK(test_shows("RPM  PWM 5%") && test_shows("0") && test_arc() == 5);

    /* The feed shows the measurement and never commands the fan. */
    ui_fan_set_live(1234, 5);
    CHECK(test_shows("1234") && test_shows("RPM  PWM 5%"));
    CHECK(test_commands == 1);

    /* A duty set elsewhere (console, PC tool) is followed without echoing it back. */
    ui_fan_set_live(2000, 80);
    CHECK(ui_fan_control()->speed_pct == 80 && test_arc() == 80);
    CHECK(test_shows("2000") && test_shows("RPM  PWM 80%"));
    CHECK(test_commands == 1 && ui_fan_live_rpm() == 2000);
    ui_fan_input(-3, false);
    CHECK(test_commands == 2 && test_last_command == 77);   /* the edit starts from the driver's duty */

    /* Stopped fan: 0, not the last value. */
    ui_fan_set_live(0, 0);
    CHECK(test_shows("0") && !test_shows("2000") && test_shows("RPM  PWM 0%"));
    CHECK(test_commands == 1 + 1);

    /* A clamped turn changes nothing, so it commands nothing. */
    ui_fan_input(-5, false);
    CHECK(test_commands == 2);
    ui_fan_set_live(4900, 100);
    ui_fan_input(5, false);
    CHECK(test_commands == 2 && ui_fan_control()->speed_pct == 100);

    /* Mode and heat edits are UI state: no fan command, no temperature. */
    ui_fan_input(0, true);
    ui_fan_input(1, false);
    CHECK(ui_fan_control()->focus == UI_CTRL_MODE && ui_fan_control()->mode == 1);
    CHECK(test_commands == 2 && test_shows("COOL") && test_shows("--.- C"));
    ui_fan_state_t scripted = {50, 435, 2, 1};
    ui_fan_set_state(&scripted);                 /* a stray caller cannot show a made-up value */
    CHECK(test_shows("--.- C") && !test_shows("43.5 C"));

    /* After a benchmark (other profile, scene recreated) the live labels are restored. */
    ui_demo_set_profile(UI_DEMO_SWEEP);
    ui_bench_create(test_display, UI_BENCH_FAN);
    test_tick = 2000;
    test_render();
    CHECK(test_shows("FAN SPEED %") && test_shows("43.5 C") && test_shows("50"));
    ui_ctrl_t saved = {100, 1, 2, UI_CTRL_SPEED};
    ui_demo_set_profile(UI_DEMO_LIVE);
    ui_fan_set_control(&saved);
    CHECK(test_shows("4900") && test_shows("RPM  PWM 100%") && test_shows("--.- C"));
    CHECK(test_commands == 2);                   /* restoring the control does not touch the fan */

    /* Other profiles: the feed is ignored and the knob stays a screen-only edit. */
    ui_demo_set_profile(UI_DEMO_OFF);
    ui_bench_create(test_display, UI_BENCH_FAN);
    test_render();
    ui_fan_set_live(1111, 40);
    CHECK(!test_shows("1111"));
    ui_fan_input(-10, false);
    CHECK(test_commands == 2 && ui_demo_get_profile() == UI_DEMO_OFF);

    lv_obj_t *arc = lv_obj_get_child(lv_display_get_screen_active(test_display), 0);
    lv_obj_add_event_cb(arc, test_count_arc, LV_EVENT_DRAW_MAIN, NULL);
    for(unsigned mode = 0; mode < 2; ++mode) {
        lv_display_set_color_format(test_display, mode ? LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565);
        ui_fan_input(-10, false);
        lv_refr_now(test_display);
        lv_obj_set_style_arc_color(arc, lv_color_hex(mode ? 0x448844 : 0x884444), LV_PART_INDICATOR);
        lv_refr_now(test_display);
        CHECK(test_arc_draws > 0);
        test_arc_draws = 0;
        for(uint16_t phase = 1; phase < 120; ++phase) {
            ui_fan_set_phase(phase);
            lv_refr_now(test_display);
        }
        CHECK(test_arc_draws == 0);
    }

    lv_display_delete(test_display);
    puts("live profile: measured number, duty caption, user-only fan command, external duty, no temperature passed");
    return 0;
}
