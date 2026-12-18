#ifndef LED_POC_H
#define LED_POC_H

#include <stdint.h>

void led_poc_help(void);
void led_poc_poll(uint32_t now_ms);
int led_poc_command(const char *line, uint32_t now_ms);

#endif
