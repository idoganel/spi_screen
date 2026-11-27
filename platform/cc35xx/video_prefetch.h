#ifndef VIDEO_PREFETCH_H
#define VIDEO_PREFETCH_H
#include "asset_pack.h"

#if CC35_VIDEO_PREFETCH
void video_prefetch_begin(const uint8_t *pack, size_t size);
void video_prefetch_prepare(const asset_entry_t *entry, uint32_t frame, unsigned band, asset_block_t *block);
void video_prefetch_finish(void);
void video_prefetch_report(void);
#endif
#endif
