#include "ui_assets.h"
#include <string.h>

static ui_assets_source_t ui_assets_source;
static lv_obj_t *ui_assets_animation;
static lv_timer_t *ui_assets_timer;
static uint32_t ui_assets_frame, ui_assets_origin;

void ui_assets_stop(void)
{
    if (ui_assets_timer) { lv_timer_delete(ui_assets_timer); ui_assets_timer = NULL; }
    ui_assets_animation = NULL;
}

static void ui_assets_deleted(lv_event_t *event)
{
    (void)event;
    ui_assets_stop();
}

static void ui_assets_advance(lv_timer_t *timer)
{
    uint32_t elapsed = lv_tick_elaps(ui_assets_origin);
    uint64_t due = (uint64_t)elapsed * ui_assets_source.fps_num /
        (1000ULL * ui_assets_source.fps_den);
    uint64_t next_ms = ((due + 1) * 1000 * ui_assets_source.fps_den +
        ui_assets_source.fps_num - 1) / ui_assets_source.fps_num;
    /* Reschedule against the origin: a 16 ms owner cadence must not turn
     * a 34 ms timer into a permanently drifting 48 ms animation period. */
    lv_timer_set_period(timer, (uint32_t)(next_ms - elapsed));
    uint32_t frame = (uint32_t)(due % ui_assets_source.frames);
    if (frame == ui_assets_frame) { return; }
    if (!ui_assets_source.provide(ui_assets_source.context, frame)) { return; }
    ui_assets_frame = frame;
    /* Only the retained image changes; LVGL blends its alpha over the scene. */
    lv_obj_invalidate(ui_assets_animation);
}

int ui_assets_create(lv_display_t *display, const ui_assets_source_t *source)
{
    if (!display || !source || !source->provide || !source->frames ||
        !source->fps_num || !source->fps_den) { return -1; }
    ui_assets_stop();
    lv_obj_t *screen = lv_display_get_screen_active(display);
    lv_obj_clean(screen);
    /* The screen survives scene changes, so don't accumulate delete callbacks. */
    lv_obj_remove_event_cb(screen, ui_assets_deleted);
    lv_obj_add_event_cb(screen, ui_assets_deleted, LV_EVENT_DELETE, NULL);
    ui_assets_source = *source;
    if (!source->provide(source->context, 0)) { return -1; }
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101b27), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);
    ui_assets_animation = lv_image_create(screen);
    lv_image_set_src(ui_assets_animation, &ui_assets_source.animation);
    lv_obj_center(ui_assets_animation);
    if (source->image.data) {
        lv_obj_t *image = lv_image_create(screen);
        lv_image_set_src(image, &ui_assets_source.image);
        lv_obj_align(image, LV_ALIGN_TOP_LEFT, 4, 4);
    }
    lv_obj_t *label = lv_label_create(screen);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_label_set_text_fmt(label, "%s  %u.%02u FPS", source->id,
        (unsigned)(source->fps_num / source->fps_den),
        (unsigned)(((uint64_t)source->fps_num * 100 / source->fps_den) % 100));
    lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -5);
    ui_assets_frame = 0;
    ui_assets_origin = lv_tick_get();
    /* Ceiling avoids advancing faster than the rational entry rate. */
    uint32_t period = (1000U * source->fps_den + source->fps_num - 1U) / source->fps_num;
    ui_assets_timer = lv_timer_create(ui_assets_advance, period ? period : 1, NULL);
    return ui_assets_timer ? 0 : -1;
}
