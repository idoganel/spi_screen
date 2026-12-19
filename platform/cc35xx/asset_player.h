#ifndef ASSET_PLAYER_H
#define ASSET_PLAYER_H
#include "lvgl.h"
/* Console handles storage/play while LVGL is synchronously paused. */
int asset_player_command(const char *line);
#if CC35_VIDEO_PROFILE || CC35_VIDEO_XFER
int asset_player_video_command(const char *line);
#endif
int asset_player_scene(lv_display_t *display);
const char *asset_player_source(void);
#if CC35_LED
/* Publish the shared send callback's edge samples once per successful frame. */
void asset_player_publish_ambient(const void *context);
#endif
/* Early boot, before LVGL or the asset service use a pack: re-validate the PSRAM
 * pack kept across a soft reset and select it, or report why not (prints one line). */
void asset_player_restore(void);
/* Console owner only; staging freezes uploads until reset_poll resets the SoC. */
const char *asset_player_save_request(unsigned operation);
int asset_player_reset_pending(void);
void asset_player_reset_poll(void);
void asset_player_help(void);
#if CC35_WIFI
#include "asset_http.h"
/* Console-task only, with LVGL paused for mutations. */
void *asset_player_receive_begin(void);
asset_error_t asset_player_receive_finish(asset_http_cursor_t *cursor, uint32_t *entries);
size_t asset_player_snapshot(char *out, size_t capacity);
#endif
#endif
