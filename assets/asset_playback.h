#ifndef ASSET_PLAYBACK_H
#define ASSET_PLAYBACK_H
#include "asset_runtime.h"
#include "asset_video.h"
typedef struct {
    uint8_t *buffers[2];
    uint32_t (*clock)(void *context);
    int (*wait)(void *context);
    int (*send)(void *context, unsigned band, const void *pixels, uint32_t bytes);
    void *context;
} asset_playback_io_t;
typedef struct {
    uint32_t decode, wait;
    uint32_t decoded, sent, compressed;
} asset_playback_frame_t;
/* One frame, allocation-free. Always drains pending DMA, including on error. */
int asset_playback_frame(asset_video_t *video, asset_pipeline_t *pipeline,
                          const asset_playback_io_t *io, asset_playback_frame_t *stats);
#endif
