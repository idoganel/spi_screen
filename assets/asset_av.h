#ifndef ASSET_AV_H
#define ASSET_AV_H
#include "asset_audio.h"
typedef struct {
    uint32_t rate, fps_num, fps_den, late, dropped, presented;
    int64_t offset_sum_us, offset_min_us, offset_max_us;
} asset_av_t;
/* Millisecond deadlines use unsigned subtraction, including tick wrap. */
typedef struct {
    uint32_t start_ms, progress_ms, completed, deadline_ms;
} asset_av_watch_t;
#define ASSET_AV_STALL_MS 5000U
#define ASSET_AV_MARGIN_MS 3000U
void asset_av_watch_begin(asset_av_watch_t *watch, uint32_t now_ms, uint32_t duration_ms);
/* Only confirmed sample completions may refresh progress. -2: stall,
 * -4: duration + margin expired, -5: audio recovery exhausted. */
int asset_av_watch_check(asset_av_watch_t *watch, uint32_t now_ms, uint32_t completed, int failed);
void asset_av_begin(asset_av_t *av, uint32_t rate, uint32_t fps_num, uint32_t fps_den);
uint32_t asset_av_sample(const asset_av_t *av, uint32_t frame);
/* -1 = wait; otherwise frame to decode, skipping if >=2 frames behind. */
int32_t asset_av_due(asset_av_t *av, uint32_t next, uint32_t total, uint32_t samples);
void asset_av_present(asset_av_t *av, uint32_t frame, uint32_t samples);
/* Reconstruct a target band's latest independent block, preserving SKIP history. */
asset_error_t asset_av_band(const asset_entry_t *video, uint32_t frame, uint32_t band, asset_block_t *block);
#endif
