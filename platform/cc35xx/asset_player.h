#ifndef ASSET_PLAYER_H
#define ASSET_PLAYER_H
#include "lvgl.h"
/* Console handles storage/play while LVGL is synchronously paused. */
int asset_player_command(const char *line);
int asset_player_scene(lv_display_t *display);
const char *asset_player_source(void);
void asset_player_help(void);
#endif
