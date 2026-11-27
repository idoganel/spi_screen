#ifndef CC35_AV_PLAYER_H
#define CC35_AV_PLAYER_H
#include "asset_playback.h"
/* Caller owns a paused LVGL and the claimed LCD bands. Synchronous, stops and
 * drains audio before returning, including when an upload requests ownership. */
int av_player_play(const asset_entry_t *video, const asset_entry_t *audio,
                   uint32_t loops, const asset_playback_io_t *io, char *text, size_t capacity);
#endif
