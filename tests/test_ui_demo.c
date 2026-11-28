#include "ui_demo.h"
#include "ui_fan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)
static ui_fan_state_t test_state;
static uint16_t test_phase;
static ui_ctrl_t test_ctrl;
static uint16_t test_rpm;
const ui_ctrl_t *ui_fan_control(void) { return &test_ctrl; }
uint16_t ui_fan_live_rpm(void) { return test_rpm; }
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
    /* LIVE: the icon follows the measured RPM, never the commanded speed or a script. */
    ui_demo_set_profile(UI_DEMO_LIVE);
    CHECK(strcmp(ui_demo_name(), "live") == 0);
    test_ctrl.speed_pct = 100;                 /* commanded, but the fan is still stopped */
    test_rpm = 0;
    test_state.speed_pct = 7;
    ui_demo_step(9800);
    ui_demo_step(9900);
    CHECK(test_phase == 126 && test_state.speed_pct == 7);   /* no rotation, no scripted state */
    test_rpm = 4900;
    ui_demo_step(10200);                       /* a gap of 256 ms or more snaps */
    CHECK(test_phase == 342);                  /* 300 ms at full scale: 216 degrees */
    ui_demo_step(10216);
    CHECK(test_phase == 353);                  /* 16 ms at 720 degrees/s = 11.52 degrees */
    test_rpm = 0;
    ui_demo_step(10232);                       /* filtered: one 16 ms step only slows the icon */
    CHECK(test_phase == 4);                    /* 353 + 10.8 degrees; a stop would stay at 353 */
    ui_demo_step(11200);
    CHECK(test_phase == 4);                    /* settled at zero: no creeping */
    ui_demo_step(12000);
    CHECK(test_phase == 4);
    test_rpm = 2450;
    test_ctrl.speed_pct = 0;                   /* half scale, whatever is commanded */
    ui_demo_step(14000);
    uint16_t base = test_phase;
    ui_demo_step(14016);
    uint16_t moved = (uint16_t)((test_phase + 360U - base) % 360U);
    CHECK(moved == 5 || moved == 6);           /* 5.76 degrees */
    puts("demo profiles: held values, integrated rotation and absolute time passed");
    return 0;
}
