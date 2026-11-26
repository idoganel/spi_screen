#include "demo_app.h"
#include "ui_app.h"
#include <stdio.h>
#include <string.h>

static demo_app_counts_t demo_counts;

/* Placeholders: they only count. The real behaviour is added by D7 (video), D5 (melody),
 * D4 (fan PWM) and D6 (low-power profile); each replaces the body of one hook below. */
static void demo_video_start(void *ctx) { (void)ctx; ++demo_counts.video_start; demo_counts.video_active = 1; }
static void demo_video_stop(void *ctx) { (void)ctx; ++demo_counts.video_stop; demo_counts.video_active = 0; }
static void demo_melody_set(void *ctx, bool on)
{
    (void)ctx;
    if(on) ++demo_counts.melody_on; else ++demo_counts.melody_off;
}
static void demo_fan_set_speed(void *ctx, uint8_t pct)
{
    (void)ctx;
    ++demo_counts.fan_speed;
    demo_counts.last_fan_pct = pct;
}
static void demo_power_profile(void *ctx, int active)
{
    (void)ctx;
    if(active) ++demo_counts.power_active; else ++demo_counts.power_watch;
}

void demo_app_create(lv_display_t *display, uint32_t now_ms)
{
    static const ui_app_hooks_t hooks = {
        demo_video_start, demo_video_stop, demo_melody_set, demo_fan_set_speed, demo_power_profile, NULL
    };
    memset(&demo_counts, 0, sizeof(demo_counts));
    (void)display;   /* ui_app_init(NULL, ...) uses the default display's active screen */
    ui_app_init(NULL, &hooks, now_ms);
}

void demo_app_step(uint32_t now_ms) { ui_app_tick(now_ms); }

void demo_app_video_finished(uint32_t now_ms)
{
    demo_counts.video_active = 0;
    ui_app_video_ended(now_ms);
}

const demo_app_counts_t *demo_app_counts(void) { return &demo_counts; }

void demo_app_report(char *out, size_t capacity)
{
    static const char *const names[] = {"watch", "fan", "video"};
    unsigned state = (unsigned)ui_app_state();
    uint8_t h, m, s;
    ui_app_time(&h, &m, &s);
    snprintf(out, capacity,
        "APP state=%s melody=%d time=%02u:%02u:%02u speed=%u video_start=%lu video_stop=%lu "
        "melody_on=%lu melody_off=%lu fan_speed=%lu power_active=%lu power_watch=%lu\r\n",
        state < 3 ? names[state] : "?", ui_app_melody() ? 1 : 0, (unsigned)h, (unsigned)m, (unsigned)s,
        (unsigned)demo_counts.last_fan_pct, (unsigned long)demo_counts.video_start,
        (unsigned long)demo_counts.video_stop, (unsigned long)demo_counts.melody_on,
        (unsigned long)demo_counts.melody_off, (unsigned long)demo_counts.fan_speed,
        (unsigned long)demo_counts.power_active, (unsigned long)demo_counts.power_watch);
}
