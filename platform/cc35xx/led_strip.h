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
/* The video producer supplies six colours from left to right. */
void led_strip_ambient(const uint32_t rgb[6]);

/* Preserve the original single-colour call as a broadcast. */
static inline void led_strip_ambient_solid(uint32_t rgb)
{
    const uint32_t colors[6] = {rgb, rgb, rgb, rgb, rgb, rgb};
    led_strip_ambient(colors);
}
#define led_strip_ambient(rgb) _Generic((rgb), uint32_t *: led_strip_ambient, \
    const uint32_t *: led_strip_ambient, default: led_strip_ambient_solid)(rgb)

/* Single console client. */
int led_strip_start(void);
void led_strip_help(void);
int led_strip_command(const char *line);

#endif
