#ifndef UI_WATCH_H
#define UI_WATCH_H
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

/* Hand angles in degrees, 0 = 12 o'clock, clockwise. */
typedef struct { int16_t hour, minute, second; } ui_watch_angles_t;

/* Pure helper (also used by the tests). Inputs are wrapped/clamped: h % 24, m and s clamped to 59. */
void ui_watch_angles(uint8_t h, uint8_t m, uint8_t s, ui_watch_angles_t *out);

/* Analog face as one 240x240 object with a custom draw callback: no image assets, no layers.
 * Only one face exists at a time. */
lv_obj_t *ui_watch_create(lv_obj_t *parent);
/* Redraws only the hands' bounding boxes: second hand alone when only the second changed. */
void ui_watch_set_time(uint8_t h, uint8_t m, uint8_t s);
void ui_watch_set_melody(bool on);
#endif
