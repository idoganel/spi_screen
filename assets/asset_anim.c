#include "asset_anim.h"
asset_error_t asset_anim_begin(asset_anim_t *anim, const asset_entry_t *entry)
{
    if(anim == NULL || entry == NULL || (entry->type != ASSET_ANIM && entry->type != ASSET_IMAGE))
        return ASSET_ERR_ARGUMENT;
    anim->entry = entry;
    anim->frame = UINT32_MAX;
    anim->buffer = NULL;
    return ASSET_OK;
}
asset_error_t asset_anim_decode(asset_anim_t *anim, uint32_t frame, void *buffer, size_t capacity)
{
    if(anim == NULL || buffer == NULL || frame >= anim->entry->frames || capacity < anim->entry->frame_bytes)
        return ASSET_ERR_ARGUMENT;
    asset_block_t block;
    asset_entry_block(anim->entry, frame, 0, &block);
    if(!(block.codec == ASSET_SKIP && anim->buffer == buffer && anim->frame != UINT32_MAX &&
         frame == anim->frame + 1U)) {
        uint32_t source = frame;
        while(block.codec == ASSET_SKIP && source > 0) asset_entry_block(anim->entry, --source, 0, &block);
        asset_error_t error = asset_block_decode(&block, buffer, capacity);
        if(error != ASSET_OK) return error;
    }
    anim->buffer = buffer;
    anim->frame = frame;
    return ASSET_OK;
}
