#include "asset_video.h"
asset_error_t asset_video_begin(asset_video_t *video, const asset_entry_t *entry)
{
    if(video == NULL || entry == NULL || entry->type != ASSET_VIDEO) return ASSET_ERR_ARGUMENT;
    video->entry = entry;
    video->frame = 0;
    video->band = 0;
    return ASSET_OK;
}
asset_error_t asset_video_next(asset_video_t *video, void *buffer, size_t capacity, asset_block_t *block)
{
    if(video == NULL) return ASSET_ERR_ARGUMENT;
    asset_error_t error = asset_entry_block(video->entry, video->frame, video->band, block);
    if(error != ASSET_OK) return error;
    error = asset_block_decode(block, buffer, capacity);
    if(error == ASSET_OK && ++video->band == 8) { video->band = 0; ++video->frame; }
    return error;
}
