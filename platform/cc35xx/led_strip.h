#ifndef LED_STRIP_H
#define LED_STRIP_H

#include <stdint.h>

#define LED_STRIP_COUNT 16u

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
/* Console owner samples this once per play, independent of OTA overlays. */
int led_strip_wants_ambient(void);
/* Ring positions run clockwise from 12 o'clock as seen from the front. */
void led_strip_ambient(const uint32_t rgb[LED_STRIP_COUNT]);

/* Preserve the original single-colour call as a broadcast. */
static inline void led_strip_ambient_solid(uint32_t rgb)
{
    uint32_t colors[LED_STRIP_COUNT];
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { colors[i] = rgb; }
    led_strip_ambient(colors);
}
#define led_strip_ambient(rgb) _Generic((rgb), uint32_t *: led_strip_ambient, \
    const uint32_t *: led_strip_ambient, default: led_strip_ambient_solid)(rgb)

/* Single console client. */
int led_strip_start(void);
void led_strip_help(void);
int led_strip_command(const char *line);

#endif
