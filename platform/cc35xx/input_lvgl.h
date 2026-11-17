#ifndef INPUT_LVGL_H
#define INPUT_LVGL_H
#include "input.h"
/* Call only from the LVGL task. */
int input_lvgl_start(void);
void input_lvgl_execute(input_event_t event, bool query, char *out, size_t capacity);
#endif
