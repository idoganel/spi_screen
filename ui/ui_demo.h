#ifndef UI_DEMO_H
#define UI_DEMO_H
#include "lvgl.h"
typedef enum { UI_DEMO_SWEEP, UI_DEMO_REALISTIC, UI_DEMO_OFF } ui_demo_profile_t;
const char *ui_demo_name(void);
void ui_demo_set_profile(ui_demo_profile_t profile);
ui_demo_profile_t ui_demo_get_profile(void);
void ui_demo_step(uint32_t now_ms);
#endif
