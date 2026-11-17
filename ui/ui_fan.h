#ifndef UI_FAN_H
#define UI_FAN_H
#include "lvgl.h"

typedef struct {
    uint8_t speed_pct;
    int16_t temp_c_x10;
    uint8_t heat_level;
    uint8_t mode;
} ui_fan_state_t;

/* One active fan scene. State is clamped to speed 0..100, heat/mode 0..3. */
void ui_fan_create(lv_display_t *disp);
void ui_fan_set_state(const ui_fan_state_t *state);
void ui_fan_set_phase(uint16_t angle_deg);
#endif
