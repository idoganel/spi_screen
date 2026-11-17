#ifndef ASSET_VIDEO_H
#define ASSET_VIDEO_H
#include "asset_pack.h"
typedef struct { const asset_entry_t *entry; uint32_t frame, band; } asset_video_t;
asset_error_t asset_video_begin(asset_video_t *video, const asset_entry_t *entry);
/* ASSET_SKIP means leave the panel band alone, NOT reuse this scratch buffer.
 * Increments band/frame after success; frame == entry->frames marks EOF. */
asset_error_t asset_video_next(asset_video_t *video, void *buffer, size_t capacity, asset_block_t *block);
#endif
