#ifndef UI_CTRL_H
#define UI_CTRL_H
#include <stdint.h>

typedef enum { UI_CTRL_SPEED, UI_CTRL_MODE, UI_CTRL_HEAT, UI_CTRL_FOCUS_COUNT } ui_ctrl_focus_t;
typedef struct {
    uint8_t speed_pct, mode, heat_level;
    ui_ctrl_focus_t focus;
} ui_ctrl_t;

void ui_ctrl_set(ui_ctrl_t *ctrl, int speed, int mode, int heat);
void ui_ctrl_turn(ui_ctrl_t *ctrl, int32_t steps);
void ui_ctrl_click(ui_ctrl_t *ctrl);
#endif
