#include "ui_demo.h"
#include "ui_fan.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)
static ui_fan_state_t test_state;
static uint16_t test_phase;
static ui_ctrl_t test_ctrl;
const ui_ctrl_t *ui_fan_control(void) { return &test_ctrl; }
void ui_fan_set_state(const ui_fan_state_t *state) { test_state = *state; }
void ui_fan_set_phase(uint16_t phase) { test_phase = phase; }
int main(void)
{
    CHECK(ui_demo_get_profile() == UI_DEMO_SWEEP);
    ui_demo_step(2000);
    CHECK(test_state.speed_pct == 50 && test_state.temp_c_x10 == 435 && test_phase == 0);
    ui_demo_set_profile(UI_DEMO_REALISTIC);
    ui_demo_step(1000);
    CHECK(test_state.speed_pct == 25 && test_phase == 0);
    ui_demo_step(1500);
    CHECK(test_state.speed_pct == 25 && test_state.temp_c_x10 == 327 && test_phase == 90);
    ui_demo_step(1999);
    CHECK(test_state.speed_pct == 25 && test_state.temp_c_x10 == 327 && test_phase == 179);
    ui_demo_step(2000);
    CHECK(test_state.speed_pct == 50 && test_phase == 180);
    ui_demo_step(4000);
    CHECK(test_state.speed_pct == 100 && test_state.heat_level == 3 && test_state.mode == 3);
    ui_demo_step(8000);
    CHECK(test_state.speed_pct == 0 && test_phase == 0);
    ui_demo_step(9500);
    CHECK(test_state.speed_pct == 25 && test_phase == 90);
    ui_demo_set_profile(UI_DEMO_OFF);
    test_ctrl.speed_pct = 50;
    ui_demo_step(9600);
    CHECK(test_phase == 126);
    test_ctrl.speed_pct = 0;
    ui_demo_step(9700);
    CHECK(test_phase == 126);
    puts("demo profiles: held values, integrated rotation and absolute time passed");
    return 0;
}
