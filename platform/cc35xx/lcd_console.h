#ifndef LCD_CONSOLE_H
#define LCD_CONSOLE_H
void lcd_console_command(char *line);
int lcd_console_diagnostics(const char *line);
void lcd_console_help(void);
#endif
