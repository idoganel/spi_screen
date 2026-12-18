#ifndef LED_STRIP_H
#define LED_STRIP_H

#include <stdint.h>

typedef enum {
    LED_STRIP_OTA_IDLE,
    LED_STRIP_OTA_VERIFYING,
    LED_STRIP_OTA_ERASING,
    LED_STRIP_OTA_WRITING,
    LED_STRIP_OTA_PASSED,
    LED_STRIP_OTA_FAILED
} led_strip_ota_phase_t;

/* Nonblocking latest values from task context. RGB is 0xRRGGBB. */
void led_strip_ota(led_strip_ota_phase_t phase, unsigned permille);
void led_strip_fan(unsigned duty_pct);
void led_strip_ambient(uint32_t rgb);

/* Single console client. */
int led_strip_start(void);
void led_strip_help(void);
int led_strip_command(const char *line);

#endif
