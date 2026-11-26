#ifndef INPUT_H
#define INPUT_H
#include "input_core.h"
#include <stddef.h>

int input_start(void);
bool input_read(input_event_t *event);
bool input_inject(input_event_t event);
/* Typed two-button events (D1). Pop is for the LVGL-side consumer only; inject goes through the input task. */
bool input_btn_pop(input_btn_event_t *event);
bool input_btn_inject(input_btn_event_t event);
void input_report(char *out, size_t capacity);
#endif
