#include "lcd_buffers.h"
#include "st7789_math.h"
#include <stddef.h>
#ifdef SPI_TARGET_CC35
#define LCD_BUFFERS_SECTION(name) __attribute__((section(name), aligned(32)))
#else
#define LCD_BUFFERS_SECTION(name)
#endif
static uint16_t lcd_buffers_dmem[2][ST7789_BAND_PIXELS]
    LCD_BUFFERS_SECTION(".internalRAM.bss.bands");
static uint16_t lcd_buffers_dtcm[2][ST7789_BAND_PIXELS]
    LCD_BUFFERS_SECTION(".dtcm_dma");
static lcd_buffers_owner_t lcd_buffers_owner;

int lcd_buffers_claim(lcd_buffers_owner_t owner)
{
    if (owner == LCD_BUFFERS_NONE || lcd_buffers_owner != LCD_BUFFERS_NONE) { return -1; }
    lcd_buffers_owner = owner;
    return 0;
}
void lcd_buffers_release(lcd_buffers_owner_t owner)
{
    if (lcd_buffers_owner == owner) { lcd_buffers_owner = LCD_BUFFERS_NONE; }
}
uint16_t *lcd_buffers_get(lcd_buffers_owner_t owner, int dmem, unsigned index)
{
    if (owner != lcd_buffers_owner || owner == LCD_BUFFERS_NONE || index > 1) { return NULL; }
    return dmem ? lcd_buffers_dmem[index] : lcd_buffers_dtcm[index];
}
