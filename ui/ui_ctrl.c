#include "ui_ctrl.h"

static uint8_t ui_ctrl_clamp(int64_t value, int maximum)
{
    return (uint8_t)(value < 0 ? 0 : value > maximum ? maximum : value);
}

void ui_ctrl_set(ui_ctrl_t *ctrl, int speed, int mode, int heat)
{
    ctrl->speed_pct = ui_ctrl_clamp(speed, 100);
    ctrl->mode = ui_ctrl_clamp(mode, 3);
    ctrl->heat_level = ui_ctrl_clamp(heat, 3);
}

void ui_ctrl_turn(ui_ctrl_t *ctrl, int32_t steps)
{
    switch(ctrl->focus) {
    case UI_CTRL_SPEED: ctrl->speed_pct = ui_ctrl_clamp((int64_t)ctrl->speed_pct + steps, 100); break;
    case UI_CTRL_MODE:
        ctrl->mode = (uint8_t)(((int64_t)ctrl->mode + steps % 4 + 4) % 4); break;
    case UI_CTRL_HEAT: ctrl->heat_level = ui_ctrl_clamp((int64_t)ctrl->heat_level + steps, 3); break;
    default: break;
    }
}

void ui_ctrl_click(ui_ctrl_t *ctrl)
{
    ctrl->focus = (ui_ctrl_focus_t)((ctrl->focus + 1) % UI_CTRL_FOCUS_COUNT);
}
