#ifndef LCD_TEST_H
#define LCD_TEST_H
typedef enum { LCD_TEST_DMEM16, LCD_TEST_DTCM8, LCD_TEST_DTCM8C } lcd_test_source_t;
const char *lcd_test_source_name(lcd_test_source_t source);
int lcd_test_draw(lcd_test_source_t source);
int lcd_test_bench(unsigned frames);
int lcd_test_raw(unsigned frames);
#endif
