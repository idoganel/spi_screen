#include "fan.h"
#include "bringup.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* FAN <0..100> | FAN STATUS. Returns 1 when the line was a FAN command (handled or
 * rejected), 0 when it is not ours so the console chain continues. The line is only
 * read; matching is case-insensitive on a private copy. */
int fan_console_command(const char *line)
{
    char word[24], text[200];
    size_t n = 0;
    while (line[n] && n < sizeof(word) - 1) {
        word[n] = (char)toupper((unsigned char)line[n]);
        ++n;
    }
    word[n] = '\0';
    if (line[n] || (strncmp(word, "FAN", 3) != 0) || (word[3] && word[3] != ' ')) { return 0; }
    const char *arg = word[3] ? word + 4 : "";
    if (!*arg || strcmp(arg, "STATUS") == 0) {
        fan_status_t s;
        fan_status(&s);
        snprintf(text, sizeof(text),
                 "FAN duty=%u%% pwm_hz=%lu tach_period_ticks=%lu pulse_ticks=%lu tick_hz=%lu rpm=%lu ppr=%u timeouts=%lu\r\n",
                 s.duty_pct, (unsigned long)s.pwm_hz, (unsigned long)s.period_ticks,
                 (unsigned long)s.pulse_ticks, (unsigned long)s.tick_hz, (unsigned long)s.rpm,
                 FAN_TACH_PPR, (unsigned long)s.timeouts);
        cc35_console_write(text);
        return 1;
    }
    if (strcmp(arg, "DIAG") == 0) {
        fan_diag_t d;
        fan_diag(&d);
        snprintf(text, sizeof(text),
                 "FAN DIAG pad=%lu low=%lu/%lu edges=%lu cntr=%lu ris=0x%lx ctl=%lu c0cfg=0x%lx pullup=%lu "
                 "c0cc=%lu pc0cc=%lu tgt=%lu precfg=0x%lx\r\n",
                 (unsigned long)d.pad_level, (unsigned long)d.pad_low, (unsigned long)d.samples,
                 (unsigned long)d.pad_edges, (unsigned long)d.cntr, (unsigned long)d.ris,
                 (unsigned long)d.ctl, (unsigned long)d.c0cfg, (unsigned long)d.pullup,
                 (unsigned long)d.c0cc, (unsigned long)d.pc0cc, (unsigned long)d.tgt, (unsigned long)d.precfg);
        cc35_console_write(text);
        return 1;
    }
    if (strncmp(arg, "PULLUP ", 7) == 0 && (arg[7] == '0' || arg[7] == '1') && !arg[8]) {
        if (fan_tach_pullup(arg[7] == '1') != 0) {
            cc35_console_write("ERROR FAN PULLUP failed\r\n");
        } else {
            cc35_console_write(arg[7] == '1' ? "FAN OK tach pull-up ON\r\n" : "FAN OK tach pull-up OFF\r\n");
        }
        return 1;
    }
    char *end;
    unsigned long duty = strtoul(arg, &end, 10);
    if (*end || end == arg || duty > 100ul || fan_set_duty((unsigned)duty) != 0) {
        cc35_console_write("ERROR FAN <0..100> | FAN STATUS\r\n");
        return 1;
    }
    snprintf(text, sizeof(text), "FAN OK duty=%lu%%\r\n", duty);
    cc35_console_write(text);
    return 1;
}
