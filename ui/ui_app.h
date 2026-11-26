#ifndef UI_APP_H
#define UI_APP_H
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

/* Button events. Numbers are shared with the input layer (platform/cc35xx/input_core.h,
 * INPUT_BTN_* / INPUT_PRESS_*); do not change them. A long press is one event when the
 * hold reaches 600 ms, the release after it produces nothing. */
#define UI_BTN_NAV 0    /* BTN-1 */
#define UI_BTN_FUNC 1   /* BTN-2 */
#define UI_PRESS_SHORT 0
#define UI_PRESS_LONG 1
typedef struct { uint8_t button; uint8_t kind; } ui_btn_event_t;

typedef enum { UI_STATE_WATCH, UI_STATE_FAN, UI_STATE_VIDEO } ui_state_t;

/* FAN with no event for this long returns to WATCH (never in VIDEO). */
#ifndef UI_APP_IDLE_MS
#define UI_APP_IDLE_MS 15000U
#endif
/* WATCH <-> FAN slide duration; about five 16 ms frames. */
#ifndef UI_APP_SLIDE_MS
#define UI_APP_SLIDE_MS 80U
#endif

/* Callbacks into the outside world. Any member may be NULL. They run on the caller's
 * thread (the LVGL task) from inside ui_app_event/tick/video_ended, so they must not
 * block and must not call back into ui_app_*. For every state change the hooks run
 * first, then the screens change: power_profile() always sees the old screen. */
typedef struct {
    void (*video_start)(void *ctx);                  /* begin playback */
    void (*video_stop)(void *ctx);                   /* user stopped it (not on natural end) */
    void (*melody_set)(void *ctx, bool on);
    void (*fan_set_speed)(void *ctx, uint8_t pct);   /* 0, 33, 66, 100 */
    void (*power_profile)(void *ctx, int active);    /* 0 = watch, 1 = active */
    void *ctx;
} ui_app_hooks_t;

/* Builds the three screens as children of parent (NULL: the active screen of the default
 * display) and starts in WATCH. The app owns and first cleans parent's children. Hooks are
 * copied. power_profile(0) is not called for the initial WATCH: the platform boots in it. */
void ui_app_init(lv_obj_t *parent_or_null, const ui_app_hooks_t *hooks, uint32_t now_ms);
void ui_app_event(ui_btn_event_t e, uint32_t now_ms);
void ui_app_video_ended(uint32_t now_ms);
void ui_app_set_rpm(uint16_t rpm);                       /* shown on the fan screen */
/* Time of day. The app keeps counting from it using the ticks, so rare calls (RTC sync)
 * are enough; calling it every second is fine too. */
void ui_app_set_time(uint8_t h, uint8_t m, uint8_t s);
void ui_app_tick(uint32_t now_ms);                       /* idle timer, clock, slide, fan icon */
ui_state_t ui_app_state(void);
bool ui_app_melody(void);
/* Current time of day as the app counts it. */
void ui_app_time(uint8_t *h, uint8_t *m, uint8_t *s);
/* Jump to a state without the slide (simulator --state, tests). Hooks run as for a normal change. */
void ui_app_start_in(ui_state_t state, uint32_t now_ms);
#endif
