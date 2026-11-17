#ifndef LCD_BUFFERS_H
#define LCD_BUFFERS_H
#include <stdint.h>
typedef enum { LCD_BUFFERS_NONE, LCD_BUFFERS_LVGL, LCD_BUFFERS_BENCH } lcd_buffers_owner_t;
/* Handoff is serialized by the LVGL request/reply queue; never call in ISR. */
int lcd_buffers_claim(lcd_buffers_owner_t owner);
void lcd_buffers_release(lcd_buffers_owner_t owner);
uint16_t *lcd_buffers_get(lcd_buffers_owner_t owner, int dmem, unsigned index);
#endif
