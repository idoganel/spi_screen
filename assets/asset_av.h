#ifndef ASSET_AV_H
#define ASSET_AV_H
#include "asset_audio.h"
typedef struct {
    uint32_t rate, fps_num, fps_den, late, dropped, presented;
    int64_t offset_sum_us, offset_min_us, offset_max_us;
} asset_av_t;
void asset_av_begin(asset_av_t *av, uint32_t rate, uint32_t fps_num, uint32_t fps_den);
uint32_t asset_av_sample(const asset_av_t *av, uint32_t frame);
/* -1 = wait; otherwise frame to decode, skipping if >=2 frames behind. */
int32_t asset_av_due(asset_av_t *av, uint32_t next, uint32_t total, uint32_t samples);
void asset_av_present(asset_av_t *av, uint32_t frame, uint32_t samples);
/* Reconstruct a target band's latest independent block, preserving SKIP history. */
asset_error_t asset_av_band(const asset_entry_t *video, uint32_t frame, uint32_t band, asset_block_t *block);
#endif
