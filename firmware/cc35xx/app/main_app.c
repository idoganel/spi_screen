#include "bringup.h"
#include "prof.h"
#include "st7789.h"
#include "lcd_console.h"
#include "lvport.h"
#include <stdio.h>
#include <ctype.h>
#include <string.h>

static void cc35_app(void *arg)
{
    char banner[192], line[128];
    size_t used = 0;
    int overflow = 0;
    uint8_t byte;
    (void)arg;
    cc35_console_init();
    snprintf(banner, sizeof(banner),
        "\r\nSPI SCREEN F2 build=%s %s %s board=#2X ET PSRAM=1 (unused) flash=IS25WJ032F UART1=115200\r\n",
        CC35_BUILD_ID, __DATE__, __TIME__);
    cc35_console_write(banner);
    cc35_memory_report();
    if (prof_init() != 0) { cc35_console_write("TIMEBASE ERROR; bench disabled\r\n"); }
    snprintf(banner, sizeof(banner), "TIMEBASE source=%lu hz=%lu\r\n",
        (unsigned long)prof_source(), (unsigned long)prof_hz());
    cc35_console_write(banner);
    cc35_console_write(st7789_init(&st7789_panel_240x240) == 0 ? "LCD INIT OK\r\n" : "LCD INIT ERROR\r\n");
    if (lvport_start() != 0) { cc35_console_write("LV START ERROR\r\n"); }
    cc35_memory_report();
    lcd_console_help();
    lvport_help();
    cc35_console_write("> ");
    for (;;) {
        if (!cc35_console_read(&byte)) { cc35_delay_ms(1); continue; }
        if (byte == '\r' || byte == '\n') {
            if (used || overflow) {
                cc35_console_write("\r\n");
                line[used] = '\0';
                if (overflow) { cc35_console_write("ERROR line too long\r\n"); }
                else if (!lvport_console_command(line)) {
                    for (char *p = line; *p; ++p) { *p = (char)toupper((unsigned char)*p); }
                    int help = strstr(line, "HELP") != NULL;
                    lcd_console_command(line);
                    if (help) { lvport_help(); }
                }
                used = 0;
                overflow = 0;
                cc35_console_write("> ");
            }
        } else if (byte == 8 || byte == 127) {
            if (used && !overflow) { --used; cc35_console_write("\b \b"); }
        } else if (byte >= 32 && byte < 127 && !overflow) {
            if (used + 1 < sizeof(line)) {
                char echo[2] = {(char)byte, 0};
                line[used++] = (char)byte;
                cc35_console_write(echo);
            } else { overflow = 1; }
        }
    }
}

int main(void)
{
    cc35_start(cc35_app);
    return 0;
}
