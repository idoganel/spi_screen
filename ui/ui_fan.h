#ifndef UI_FAN_H
#define UI_FAN_H
#include "lvgl.h"
#include "ui_ctrl.h"

typedef struct {
    uint8_t speed_pct;
    int16_t temp_c_x10;
    uint8_t heat_level;
    uint8_t mode;
} ui_fan_state_t;

/* One active fan scene. State is clamped to speed 0..100, heat/mode 0..3. */
void ui_fan_create(lv_display_t *disp);
/* Same scene built inside any 240x240 root object (used by ui_app). */
void ui_fan_create_in(lv_obj_t *root);
void ui_fan_set_state(const ui_fan_state_t *state);
void ui_fan_set_phase(uint16_t angle_deg);
lv_group_t *ui_fan_group(void);
const ui_ctrl_t *ui_fan_control(void);
void ui_fan_set_control(const ui_ctrl_t *ctrl);
void ui_fan_input(int32_t steps, bool click);
/* Forward a group key from the simulator's existing bubbling key handler. */
void ui_fan_key(uint32_t key);
#endif
