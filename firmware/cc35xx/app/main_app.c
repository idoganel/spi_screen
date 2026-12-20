#include "bringup.h"
#if CC35_OTA_LITE
#include "../ota_lite/ota_lite.h"
#else
#include "asset_player.h"
#endif
#include "audio_i2s.h"
#include "prof.h"
#include "st7789.h"
#if !CC35_OTA_LITE
#include "lcd_console.h"
#include "lvport.h"
#include "fan.h"
#if CC35_LED
#include "led_strip.h"
#endif
#include "sys_stats.h"
#if CC35_LVGL_DEMOS
#include "lvdemos/ui_lvdemos.h"
#endif
#endif
#include "wifi_join.h"
#if CC35_SIV_OTA
#include "ota_verify.h"
#endif
#if CC35_XFLASH
#include "xflash.h"
#endif
#if CC35_FLASH_RADIO_TEST
#include "flash_stress.h"
#endif
#if CC35_HSM_I2S_TEST
#include "hsm_i2s_test.h"
#endif
#if CC35_WIFI
#include "wifi.h"
#if !CC35_OTA_LITE
#include "asset_service.h"
#endif
#endif
#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include <FreeRTOS.h>
#include <task.h>

#define BENCH_VALUE_TEXT_(value) #value
#define BENCH_VALUE_TEXT(value) BENCH_VALUE_TEXT_(value)
#if CC35_FLASH_MB == 16
#define MAIN_FLASH_NAME "W25Q12PW"
#else
#define MAIN_FLASH_NAME "IS25WJ032F"
#endif
/* O1c: what the image can do over Wi-Fi and which main flash it was built for. Only images with the
 * OTA server report it; the default product's BENCH INFO text stays as it was. */
#if CC35_OTA_INSTALL
#define BENCH_OTA_FIELDS " ota=install flash_mb=" BENCH_VALUE_TEXT(CC35_FLASH_MB) " version=" CC35_IMAGE_VERSION
#elif CC35_SIV_OTA
#define BENCH_OTA_FIELDS " ota=verify flash_mb=" BENCH_VALUE_TEXT(CC35_FLASH_MB)
#else
#define BENCH_OTA_FIELDS ""
#endif

static int cc35_app_is_reset(const char *line)
{
    static const char word[] = "RESET";
    while (*line == ' ' || *line == '\t') { ++line; }
    for (size_t i = 0; i < sizeof(word) - 1; ++i) {
        if (toupper((unsigned char)line[i]) != word[i]) { return 0; }
    }
    line += sizeof(word) - 1;
    while (*line == ' ' || *line == '\t') { ++line; }
    return *line == '\0';
}

static void cc35_app(void *arg)
{
#if !CC35_OTA_LITE
#if CC35_SIV_OTA
    /* BENCH INFO also reports ota=, flash_mb= and the version. */
    char banner[384];
#else
    char banner[256];
#endif
#endif
    char line[256];
    size_t used = 0;
    int overflow = 0;
    uint32_t last_byte = 0;
    unsigned empty_reads = 0;
    TickType_t poll_wait = 0;
    uint8_t byte;
    (void)arg;
    cc35_console_init();
#if CC35_OTA_LITE
    ota_lite_start();
#else
    snprintf(banner, sizeof(banner),
        "\r\nSPI SCREEN build=%s %s %s board=#2X ET PSRAM=1 assets flash=" MAIN_FLASH_NAME " UART1=" CC35_CONSOLE_BAUD_TEXT " CC35_FLASH_RADIO_TEST=%d CC35_WIFI_BOUNCE_CPU=%d\r\n",
        CC35_BUILD_ID, __DATE__, __TIME__, CC35_FLASH_RADIO_TEST, CC35_WIFI_BOUNCE_CPU);
    cc35_console_write(banner);
#if CC35_FLASH_RADIO_TEST || CC35_ERASE_AUDIO
    cc35_console_write("AUDIO CC35_ERASE_AUDIO=" BENCH_VALUE_TEXT(CC35_ERASE_AUDIO)
                       " CC35_AUDIO_FRAMES=" BENCH_VALUE_TEXT(AUDIO_I2S_FRAMES)
#if CC35_ERASE_AUDIO == 2
                       " CC35_ERASE_AUDIO_MS=" BENCH_VALUE_TEXT(CC35_ERASE_AUDIO_MS)
#endif
                       "\r\n");
#endif
#if CC35_OTA_INSTALL
    /* Same markers as the lite image: the version tells two installed images apart, and a trial
     * prints OTA TRIAL from ota_verify_boot(). Before any other flash user. */
    cc35_console_write("SPI SCREEN version=" CC35_IMAGE_VERSION " flash_mb=" BENCH_VALUE_TEXT(CC35_FLASH_MB) "\r\n");
    ota_verify_boot();
#endif
    cc35_memory_report();
    if (prof_init() != 0) { cc35_console_write("TIMEBASE ERROR; bench disabled\r\n"); }
    snprintf(banner, sizeof(banner), "TIMEBASE source=%lu hz=%lu\r\n",
        (unsigned long)prof_source(), (unsigned long)prof_hz());
    cc35_console_write(banner);
    /* After the timebase (the validation time is measured) and before LVGL or the
     * asset service can touch a pack. */
    asset_player_restore();
    cc35_console_write(st7789_init(&st7789_panel_240x240) == 0 ? "LCD INIT OK\r\n" : "LCD INIT ERROR\r\n");
#if CC35_XFLASH
    xflash_probe();
#endif
    if (lvport_start() != 0) { cc35_console_write("LV START ERROR\r\n"); }
    /* PWM idles at 0 %, so a fan that is wired up stays stopped until FAN <duty>. */
    cc35_console_write(fan_init() == 0 ? "FAN INIT OK; FAN <0..100> | FAN STATUS\r\n" : "FAN INIT ERROR\r\n");
#if CC35_WIFI
    if (asset_service_init() || wifi_init()) { cc35_console_write("WIFI INIT ERROR\r\n"); }
    cc35_console_write("WIFI JOIN <ssid> <password> | STATUS | STATS | LEAVE (SSID/password echo as *)\r\n");
#endif
    cc35_memory_report();
    lcd_console_help();
#if CC35_LED
    if (led_strip_start()) { cc35_console_write("LED START ERROR\r\n"); }
    led_strip_help();
#endif
#if CC35_XFLASH
    xflash_console_help();
#endif
    lvport_help();
#if CC35_SIV_OTA
    (void)ota_verify_command("OTA");
#endif
#if CC35_HSM_I2S_TEST
    hsm_i2s_test_help();
#endif
    if (sys_stats_start()) { cc35_console_write("ERROR SYS start\r\n"); }
#endif
    cc35_console_write("> ");
    for (;;) {
#if CC35_WIFI && !CC35_OTA_LITE
        /* HTTP jobs can wake the idle console before its next UART poll. */
        if (asset_service_poll(poll_wait)) { empty_reads = 0; }
#else
        if (poll_wait) { vTaskDelay(poll_wait); }
#endif
        poll_wait = 0;
#if CC35_HSM_I2S_TEST
        hsm_i2s_test_poll();
#endif
#if CC35_OTA_LITE
        ota_lite_poll();
#else
        asset_player_reset_poll();
#endif
        uint32_t now = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
        if ((used || overflow) && now - last_byte >= 5000) {
            wifi_join_zero(line, sizeof(line)); used = 0; overflow = 0;
            cc35_console_write("ERROR incomplete line cleared\r\n> ");
        }
        if (!cc35_console_read(&byte)) {
            /* At 4 Mbaud 8N1, 10 ticks admit 4,000 of 8,192 bytes. Keep
             * partial lines and pending resets on the original cadence.
             * ASSET LOAD owns its own bulk reader after the handshake. */
            if (empty_reads < 4) { ++empty_reads; }
            if (empty_reads == 4 && !used && !overflow
#if !CC35_OTA_LITE
                && !asset_player_reset_pending()
#endif
            ) {
                poll_wait = 10;
            } else {
                cc35_delay_ms(1);
            }
            continue;
        }
        empty_reads = 0;
        last_byte = now;
        if (byte == '\r' || byte == '\n') {
            if (used || overflow) {
                cc35_console_write("\r\n");
                line[used] = '\0';
                if (overflow) { cc35_console_write("ERROR line too long\r\n"); }
                /* Before the busy check: RESET must also work mid-upload. */
                else if (cc35_app_is_reset(line)) { cc35_system_reset(); }
#if CC35_OTA_LITE
                else if (!ota_lite_command(line) && !wifi_command(line) && !audio_i2s_command(line)) {
                    cc35_console_write("ERROR unknown command; HELP\r\n");
                }
#else
                else if (sys_stats_command(line)) { }
                else if (sys_timeline_command(line)) { }
                else if (lcd_console_diagnostics(line)) { }
                else if (fan_console_command(line)) { }
#if CC35_LED
                else if (led_strip_command(line)) { }
#endif
                else if (!strcmp(line, "BENCH INFO")) {
                    snprintf(banner, sizeof(banner), "BENCH build=%s variant=%s spi_hz=%lu hsm=%s prio=%s trace=%u hif=%s"
                             BENCH_OTA_FIELDS
                             " video_profile=" BENCH_VALUE_TEXT(CC35_VIDEO_PROFILE)
                             " lz4_fast=" BENCH_VALUE_TEXT(CC35_LZ4_FAST)
                             " video_prefetch=" BENCH_VALUE_TEXT(CC35_VIDEO_PREFETCH_NAME)
                             " video_xfer=" BENCH_VALUE_TEXT(CC35_VIDEO_XFER_NAME)
                             " tasklog=" BENCH_VALUE_TEXT(CC35_SYS_TASKLOG)
#if CC35_LVGL_DEMOS
                             " lvgl_demos=" UI_LVDEMOS_NAMES
#else
                             " lvgl_demos=0"
#endif
                             " audio_ring=%u\r\n",
                             CC35_BUILD_ID,
#if CC35_SIV_OTA
                             "product-siv",
#else
                             "product",
#endif
                             (unsigned long)st7789_actual_hz(),
                             CC35_HSM_BLOCKING ? "blocking" : "polling",
                             CC35_MEDIA_PRIO == 2 ? "media-high" : CC35_MEDIA_PRIO ? "media" : "shared",
                             (unsigned)CC35_BENCH_TRACE, CC35_WIFI_BOUNCE_CPU ? "cpu" : "sdk", (unsigned)AUDIO_I2S_RING);
                    cc35_console_write(banner);
                }
#if CC35_SIV_OTA
                else if (ota_verify_command(line)) { }
#endif
#if CC35_HSM_I2S_TEST
                else if (hsm_i2s_test_command(line)) { }
                else if (hsm_i2s_test_busy()) { cc35_console_write("HSMI2S BUSY; STATUS / STOP / RESET\r\n"); }
#endif
#if CC35_XFLASH
                else if (xflash_console_command(line)) { }
#endif
#if CC35_FLASH_RADIO_TEST
                else if (flash_stress_command(line)) { }
#endif
#if CC35_WIFI
                else if ((!strcmp(line, "WIFI STATUS") || !strcmp(line, "WIFI STATS")) && wifi_command(line)) { }
#endif
                else if (asset_player_reset_pending()) { cc35_console_write("ERROR reset pending\r\n"); }
#if CC35_WIFI
                else if (asset_service_upload_pending()) { cc35_console_write("ERROR upload busy\r\n"); }
                else if (wifi_command(line)) { }
#endif
#if CC35_VIDEO_PROFILE || CC35_VIDEO_XFER
                else if (asset_player_video_command(line)) { }
#endif
                else if (
                    !audio_i2s_command(line) && !lvport_console_command(line)) {
                    for (char *p = line; *p; ++p) { *p = (char)toupper((unsigned char)*p); }
                    int help = strstr(line, "HELP") != NULL;
                    lcd_console_command(line);
                    if (help) {
                        lvport_help();
#if CC35_LED
                        led_strip_help();
#endif
#if CC35_HSM_I2S_TEST
                        hsm_i2s_test_help();
#endif
#if CC35_XFLASH
                        xflash_console_help();
#endif
                    }
                }
#if CC35_WIFI
                if (!asset_service_upload_pending()) { asset_service_refresh(); }
#endif
#endif
                wifi_join_zero(line, sizeof(line));
                used = 0;
                overflow = 0;
                cc35_console_write("> ");
            }
        } else if (byte == 8 || byte == 127) {
            if (used && !overflow) { line[--used] = 0; }
        } else if (byte >= 32 && byte < 127 && !overflow) {
            if (used + 1 < sizeof(line)) {
                /* Echo for humans, but never the SSID/password: everything
                 * after a "WIFI JOIN " prefix echoes as '*'. */
                static const char join_prefix[] = "WIFI JOIN ";
                size_t k = 0;
                while (k < used && k < sizeof(join_prefix) - 1 &&
                       toupper((unsigned char)line[k]) == join_prefix[k]) { ++k; }
#if CC35_OTA_LITE
                static const char save_prefix[] = "WIFI SAVE ";
                size_t s = 0;
                while (s < used && s < sizeof(save_prefix) - 1 &&
                       toupper((unsigned char)line[s]) == save_prefix[s]) { ++s; }
                int masked = k == sizeof(join_prefix) - 1 || s == sizeof(save_prefix) - 1;
                char echo[2] = {masked ? '*' : (char)byte, 0};
#else
                char echo[2] = {(used >= sizeof(join_prefix) - 1 && k == sizeof(join_prefix) - 1) ? '*' : (char)byte, 0};
#endif
                line[used++] = (char)byte;
                cc35_console_write(echo);
            } else { overflow = 1; }
        }
    }
}

int main(void)
{
    cc35_start(cc35_app);
    return 0;
}
