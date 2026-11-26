#ifndef DEMO_APP_H
#define DEMO_APP_H
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

/* Platform side of the demo state machine (ui/ui_app.c): owns the hooks and counts every call.
 * The hooks are placeholders until the real drivers exist: video (D7), melody (D5), fan PWM (D4)
 * and the power profile (D6). All functions run in the LVGL task. */

typedef struct {
    uint32_t video_start, video_stop, melody_on, melody_off, fan_speed, power_active, power_watch;
    uint8_t last_fan_pct;
    int video_active;   /* 1 between video_start and video_stop / video end */
} demo_app_counts_t;

/* Builds the three demo screens on the active screen of display and starts in WATCH. */
void demo_app_create(lv_display_t *display, uint32_t now_ms);
/* Once per LVGL frame, before lv_timer_handler(). */
void demo_app_step(uint32_t now_ms);
/* The video player calls this when a clip ends by itself (D7). Unused until then. */
void demo_app_video_finished(uint32_t now_ms);
const demo_app_counts_t *demo_app_counts(void);
/* One line: "APP state=watch|fan|video melody=0|1 speed=<pct> video_start=.. ..." */
void demo_app_report(char *out, size_t capacity);
#endif
