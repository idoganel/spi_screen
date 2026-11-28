/* Adapted from LVGL demos/widgets/lv_demo_widgets.c and its tab contents.
 * Copyright (c) 2025 LVGL Kft
 * SPDX-License-Identifier: MIT
 */
#include "ui_lvdemos.h"

static void lv_demo_widgets_scroll_y(void *object, int32_t value)
{
    lv_obj_scroll_to_y(object, value, LV_ANIM_OFF);
}

static void lv_demo_widgets_start_slideshow(lv_obj_t *tabview);

static void lv_demo_widgets_next_tab(lv_anim_t *animation)
{
    lv_obj_t *tabview = lv_anim_get_user_data(animation);
    uint32_t next = (lv_tabview_get_tab_active(tabview) + 1) % 3;
    lv_tabview_set_active(tabview, next, LV_ANIM_ON);
    lv_demo_widgets_start_slideshow(tabview);
}

static void lv_demo_widgets_start_slideshow(lv_obj_t *tabview)
{
    lv_obj_update_layout(tabview);
    lv_obj_t *content = lv_tabview_get_content(tabview);
    lv_obj_t *tab = lv_obj_get_child(content, (int32_t)lv_tabview_get_tab_active(tabview));
    lv_obj_scroll_to_y(tab, 0, LV_ANIM_OFF);
    int32_t distance = lv_obj_get_scroll_bottom(tab);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, tab);
    lv_anim_set_user_data(&animation, tabview);
    lv_anim_set_values(&animation, 0, distance);
    lv_anim_set_exec_cb(&animation, lv_demo_widgets_scroll_y);
    lv_anim_set_duration(&animation, 2300);
    lv_anim_set_reverse_duration(&animation, 1900);
    lv_anim_set_delay(&animation, 500);
    lv_anim_set_completed_cb(&animation, lv_demo_widgets_next_tab);
    lv_anim_start(&animation);
}

static lv_obj_t *lv_demo_widgets_card(lv_obj_t *tab, int32_t y, int32_t height, const char *title)
{
    lv_obj_t *card = ui_lvdemos_box(tab, 10, y, 220, height, 0x213342, 10);
    ui_lvdemos_label(card, title, 12, 10, &lv_font_montserrat_20, 0xf3f7fa);
    return card;
}

static void lv_demo_widgets_profile(lv_obj_t *tab)
{
    lv_obj_t *card = lv_demo_widgets_card(tab, 10, 112, "Profile");
    ui_lvdemos_box(card, 12, 46, 48, 48, 0x207e8a, LV_RADIUS_CIRCLE);
    ui_lvdemos_label(card, "LV", 25, 61, &lv_font_montserrat_14, 0xffffff);
    ui_lvdemos_label(card, "John Smith", 71, 48, &lv_font_montserrat_14, 0xf3f7fa);
    ui_lvdemos_label(card, "Product designer", 71, 74, &lv_font_montserrat_14, 0xa5bccd);
    card = lv_demo_widgets_card(tab, 132, 167, "Settings");
    ui_lvdemos_label(card, LV_SYMBOL_OK "  Notifications\n\n"
                          LV_SYMBOL_OK "  Weekly reports\n\n"
                          LV_SYMBOL_CLOSE "  Public profile",
                     12, 49, &lv_font_montserrat_14, 0xa5bccd);
}

static void lv_demo_widgets_analytics(lv_obj_t *tab)
{
    static const int32_t values[] = {38, 55, 43, 72, 62, 84, 69};
    lv_obj_t *card = lv_demo_widgets_card(tab, 10, 151, "Monthly revenue");
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        int32_t height = values[i];
        ui_lvdemos_box(card, 14 + (int32_t)i * 28, 135 - height, 18, height,
                       i == 5 ? 0x7ee4cf : 0x318b9e, 3);
    }
    card = lv_demo_widgets_card(tab, 171, 131, "Monthly target");
    lv_obj_t *bar = lv_bar_create(card);
    lv_obj_set_pos(bar, 12, 54);
    lv_obj_set_size(bar, 196, 14);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x101922), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x7ee4cf), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 4, LV_PART_INDICATOR);
    lv_bar_set_value(bar, 72, LV_ANIM_OFF);
    ui_lvdemos_label(card, "72% of goal", 12, 83, &lv_font_montserrat_14, 0xa5bccd);
}

static void lv_demo_widgets_shop(lv_obj_t *tab)
{
    static const char *const products[] = {"Headphones", "Wireless speaker", "Smart watch"};
    static const char *const prices[] = {"$49.00", "$79.00", "$129.00"};
    for (unsigned i = 0; i < 3; ++i) {
        lv_obj_t *card = lv_demo_widgets_card(tab, 10 + (int32_t)i * 101, 91, products[i]);
        ui_lvdemos_label(card, prices[i], 12, 49, &lv_font_montserrat_14, 0x7ee4cf);
        ui_lvdemos_label(card, LV_SYMBOL_PLUS "  Add", 144, 49, &lv_font_montserrat_14, 0xf3f7fa);
    }
}

void ui_lvdemos_widgets(lv_obj_t *root)
{
    lv_obj_t *tabview = lv_tabview_create(root);
    lv_obj_set_size(tabview, lv_pct(100), lv_pct(100));
    lv_tabview_set_tab_bar_size(tabview, 42);
    lv_obj_t *bar = lv_tabview_get_tab_bar(tabview);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x182632), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(bar, lv_color_hex(0xa5bccd), 0);
    lv_demo_widgets_profile(lv_tabview_add_tab(tabview, "Profile"));
    lv_demo_widgets_analytics(lv_tabview_add_tab(tabview, "Analytics"));
    lv_demo_widgets_shop(lv_tabview_add_tab(tabview, "Shop"));
    for (int32_t i = 0; i < 3; ++i) {
        lv_obj_t *button = lv_obj_get_child(bar, i);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x29505d), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(button, lv_color_hex(0x7ee4cf), LV_STATE_CHECKED);
    }
    lv_obj_set_style_anim_duration(lv_tabview_get_content(tabview), 280, 0);
    lv_demo_widgets_start_slideshow(tabview);
}
