#include "ota_lite.h"
#include "ota_lite_profile.h"
#include "bringup.h"
#include "prof.h"
#include "st7789.h"
#include "wifi.h"
#include <string.h>
#if CC35_SIV_OTA
#include "ota_verify.h"
#include <stdio.h>
#endif

#if CC35_OTA_LITE_LVGL
#include "lvgl.h"
#include <FreeRTOS.h>
#include <task.h>
#include <stdatomic.h>

static uint16_t ota_lite_band[240 * 16]
    __attribute__((section(".internalRAM.bss.lite_display"), aligned(32)));
static lv_obj_t *ota_lite_wifi_label;
static lv_obj_t *ota_lite_progress_bar;
static _Atomic unsigned ota_lite_legacy_percent;
static int ota_lite_wifi_ready;
#if CC35_SIV_OTA
static lv_obj_t *ota_lite_state_label, *ota_lite_rate_label;
static uint32_t ota_lite_refreshes, ota_lite_fps;

static void ota_lite_refresh(lv_event_t *event)
{
    (void)event;
    ++ota_lite_refreshes;
}
#endif

static uint32_t ota_lite_tick(void)
{
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static void ota_lite_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    uint16_t width = (uint16_t)lv_area_get_width(area);
    uint16_t height = (uint16_t)lv_area_get_height(area);
    if (st7789_set_window((uint16_t)area->x1, (uint16_t)area->y1, width, height) == 0 &&
        st7789_write_async(pixels, (size_t)width * height, ST7789_ORDER_NATIVE) == 0) {
        (void)st7789_wait();
    }
    lv_display_flush_ready(display);
}

static void ota_lite_screen(void)
{
    lv_init();
    lv_tick_set_cb(ota_lite_tick);
    lv_display_t *display = lv_display_create(240, 240);
    if (!display) { return; }
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, ota_lite_band, NULL, sizeof(ota_lite_band),
        LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, ota_lite_flush);
#if CC35_SIV_OTA
    lv_display_add_event_cb(display, ota_lite_refresh, LV_EVENT_RENDER_READY, NULL);
#endif

    lv_obj_t *screen = lv_display_get_screen_active(display);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x142123), 0);
    lv_obj_set_style_text_color(screen, lv_color_white(), 0);
    lv_obj_t *version = lv_label_create(screen);
    lv_label_set_text_static(version, "SPI Screen " CC35_IMAGE_VERSION);
    lv_obj_align(version, LV_ALIGN_TOP_MID, 0, 46);
    ota_lite_wifi_label = lv_label_create(screen);
    lv_label_set_text_static(ota_lite_wifi_label, "Wi-Fi disconnected");
    lv_obj_align(ota_lite_wifi_label, LV_ALIGN_TOP_MID, 0, 82);
    lv_obj_t *label = lv_label_create(screen);
    lv_label_set_text_static(label, "OTA idle");
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 136);
#if CC35_SIV_OTA
    ota_lite_state_label = label;
    ota_lite_rate_label = lv_label_create(screen);
    lv_label_set_text_static(ota_lite_rate_label, "0 KB/s");
    lv_obj_align(ota_lite_rate_label, LV_ALIGN_TOP_MID, 0, 189);
#endif
    ota_lite_progress_bar = lv_bar_create(screen);
    lv_obj_set_size(ota_lite_progress_bar, 160, 12);
    lv_obj_align(ota_lite_progress_bar, LV_ALIGN_TOP_MID, 0, 164);
    lv_obj_set_style_bg_color(ota_lite_progress_bar, lv_color_hex(0x34494b), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ota_lite_progress_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ota_lite_progress_bar, lv_color_hex(0x52d8a2), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(ota_lite_progress_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(ota_lite_progress_bar, 0, 100);
    lv_bar_set_value(ota_lite_progress_bar, 0, LV_ANIM_OFF);
    lv_timer_handler();
}
#endif

void ota_lite_set_progress(unsigned percent)
{
#if CC35_OTA_LITE_LVGL
    atomic_store(&ota_lite_legacy_percent, percent > 100 ? 100 : percent);
#else
    (void)percent;
#endif
}

void ota_lite_poll(void)
{
#if CC35_OTA_LITE_LVGL
    if (!ota_lite_progress_bar) { return; }
    static uint32_t last;
    uint32_t now = ota_lite_tick();
#if CC35_SIV_OTA
    if (now - last >= 250) {
        char address[16], wifi[48], status[64], rate[32];
        int up = ota_lite_wifi_ready && wifi_lite_ip(address);
        snprintf(wifi, sizeof(wifi), up ? "Wi-Fi %s" : "Wi-Fi disconnected", up ? address : "");
        if (strcmp(lv_label_get_text(ota_lite_wifi_label), wifi)) { lv_label_set_text(ota_lite_wifi_label, wifi); }
        ota_lite_progress progress;
        ota_verify_progress(&progress);
        if (progress.reason) {
            snprintf(status, sizeof(status), "OTA failed %s", progress.reason);
        } else if (!strcmp(progress.phase, "writing") || !strcmp(progress.phase, "verifying")) {
            snprintf(status, sizeof(status), "OTA %s %lu%%", progress.phase, (unsigned long)progress.percent);
        } else {
            snprintf(status, sizeof(status), "OTA %s", progress.phase);
        }
        if (strcmp(lv_label_get_text(ota_lite_state_label), status)) { lv_label_set_text(ota_lite_state_label, status); }
        snprintf(rate, sizeof(rate), "%lu KB/s", (unsigned long)progress.kb_s);
        if (strcmp(lv_label_get_text(ota_lite_rate_label), rate)) { lv_label_set_text(ota_lite_rate_label, rate); }
        lv_bar_set_value(ota_lite_progress_bar, (int32_t)progress.percent, LV_ANIM_OFF);
        ota_lite_fps = ota_lite_refreshes * 1000u / (now - last);
        ota_lite_refreshes = 0;
        last = now;
    }
#else
    static int was_up;
    if (ota_lite_wifi_ready && now - last >= 250) {
        char status[512];
        int up = wifi_json(status, sizeof(status)) && strstr(status, "\"up\":true") != NULL;
        if (up != was_up) {
            lv_label_set_text_static(ota_lite_wifi_label, up ? "Wi-Fi connected" : "Wi-Fi disconnected");
            was_up = up;
        }
        last = now;
    }
    int32_t progress = (int32_t)atomic_load(&ota_lite_legacy_percent);
    if (lv_bar_get_value(ota_lite_progress_bar) != progress) {
        lv_bar_set_value(ota_lite_progress_bar, progress, LV_ANIM_OFF);
    }
#endif
    lv_timer_handler();
#endif
}

void ota_lite_start(void)
{
    cc35_console_write("\r\nSPI SCREEN OTA LITE version=" CC35_IMAGE_VERSION " build=" CC35_BUILD_ID
                       " UART1=" CC35_CONSOLE_BAUD_TEXT "\r\n");
#if CC35_SIV_OTA
    ota_verify_boot();
#endif
    if (prof_init() != 0) { cc35_console_write("TIMEBASE ERROR\r\n"); }
    if (st7789_init(&st7789_panel_240x240) != 0) {
        cc35_console_write("LCD INIT ERROR\r\n");
    } else {
        cc35_console_write("LCD INIT OK\r\n");
#if CC35_OTA_LITE_LVGL
        ota_lite_screen();
#else
        (void)st7789_fill(0);
#endif
    }
    int ready = wifi_init() == 0;
#if CC35_OTA_LITE_LVGL
    ota_lite_wifi_ready = ready;
#endif
    if (!ready) { cc35_console_write("WIFI INIT ERROR\r\n"); }
    ota_lite_profile_boot(ready);
    cc35_console_write("HELP | SYS VERSION | MEM | RESET | WIFI JOIN/SAVE/FORGET/STATUS/LEAVE | AUDIO HELP\r\n");
}

int ota_lite_command(char *line)
{
#if CC35_SIV_OTA
    if (ota_verify_command(line)) { return 1; }
#if CC35_OTA_LITE_LVGL
    if (!strcmp(line, "LV STATS")) {
        char out[48];
        snprintf(out, sizeof(out), "LV STATS refresh_fps=%lu\r\n", (unsigned long)ota_lite_fps);
        cc35_console_write(out);
        return 1;
    }
#endif
#endif
    if (strcmp(line, "SYS VERSION") == 0) {
        cc35_console_write("SYS VERSION " CC35_IMAGE_VERSION "\r\n");
    } else if (strcmp(line, "MEM") == 0) {
        cc35_memory_report();
    } else if (strcmp(line, "HELP") == 0) {
        cc35_console_write("SYS VERSION | MEM | RESET | WIFI JOIN/SAVE <ssid> <password>\r\n"
            "WIFI FORGET | WIFI STATUS | WIFI STATS | WIFI LEAVE | AUDIO HELP\r\n");
#if CC35_SIV_OTA
        cc35_console_write("OTA STATUS | OTA ACCEPT | OTA REJECT | OTA REBOOT | OTA RATE <KB/s|0>\r\n");
#endif
    } else {
        return ota_lite_profile_command(line);
    }
    return 1;
}
