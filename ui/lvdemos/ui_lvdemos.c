#include "ui_lvdemos.h"
#include <ctype.h>

static const struct {
    const char *name;
    void (*create)(lv_obj_t *);
} ui_lvdemos_scenes[] = {
    {"widgets", ui_lvdemos_widgets},
    {"benchmark", ui_lvdemos_benchmark},
    {"music", ui_lvdemos_music},
    {"stress", ui_lvdemos_stress},
};

ui_lvdemos_scene_t ui_lvdemos_parse(const char *name)
{
    for (unsigned i = 0; i < sizeof(ui_lvdemos_scenes) / sizeof(ui_lvdemos_scenes[0]); ++i) {
        const char *expected = ui_lvdemos_scenes[i].name;
        const char *given = name;
        while (*expected && *expected == tolower((unsigned char)*given)) {
            ++expected;
            ++given;
        }
        if (!*expected && !*given) { return (ui_lvdemos_scene_t)(i + 1); }
    }
    return UI_LVDEMOS_NONE;
}

const char *ui_lvdemos_name(ui_lvdemos_scene_t scene)
{
    return ui_lvdemos_scenes[scene - 1].name;
}

lv_obj_t *ui_lvdemos_box(lv_obj_t *parent, int32_t x, int32_t y, int32_t width, int32_t height,
                        uint32_t color, int32_t radius)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_scrollable(box, false);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, width, height);
    lv_obj_set_style_bg_color(box, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, radius, 0);
    return box;
}

lv_obj_t *ui_lvdemos_label(lv_obj_t *parent, const char *text, int32_t x, int32_t y,
                          const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text_static(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    return label;
}

static void ui_lvdemos_delete_timer(lv_event_t *event)
{
    lv_timer_delete(lv_event_get_user_data(event));
}

lv_timer_t *ui_lvdemos_timer(lv_obj_t *owner, lv_timer_cb_t callback, uint32_t period)
{
    lv_timer_t *timer = lv_timer_create(callback, period, owner);
    lv_obj_add_event_cb(owner, ui_lvdemos_delete_timer, LV_EVENT_DELETE, timer);
    return timer;
}

void ui_lvdemos_create(lv_display_t *display, ui_lvdemos_scene_t scene)
{
    lv_obj_t *screen = lv_display_get_screen_active(display);
    lv_obj_clean(screen);
    lv_obj_remove_style_all(screen);
    lv_obj_set_scrollable(screen, false);
    /* Keep scene events and timers on a child so existing screen owners can clean them. */
    lv_obj_t *root = ui_lvdemos_box(screen, 0, 0, 240, 240, 0x101922, 0);
    ui_lvdemos_scenes[scene - 1].create(root);
}
