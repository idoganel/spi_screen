#ifndef ASSET_PLAYBACK_H
#define ASSET_PLAYBACK_H
#include <stdbool.h>
#include "asset_runtime.h"
#include "asset_video.h"
typedef struct {
    uint8_t *buffers[2];
    uint32_t (*clock)(void *context);
    int (*wait)(void *context);
    int (*send)(void *context, unsigned band, const void *pixels, uint32_t bytes);
    void *context;
#if CC35_VIDEO_XFER == 1
    void (*swap)(uint8_t *pixels, uint32_t bytes);
#endif
#if CC35_VIDEO_PREFETCH
    void (*prepare)(const asset_entry_t *entry, uint32_t frame, unsigned band, asset_block_t *block);
    void (*finish)(void);
#endif
} asset_playback_io_t;
#if CC35_VIDEO_PROFILE
enum {
    ASSET_PROFILE_LZ4, ASSET_PROFILE_SKIP_RAW, ASSET_PROFILE_HANDOFF,
    ASSET_PROFILE_SPI_WAIT, ASSET_PROFILE_SLEEP, ASSET_PROFILE_SWAP,
    ASSET_PROFILE_PREFETCH, ASSET_PROFILE_COUNT
};
#endif
typedef struct {
    uint32_t decode, wait;
    uint32_t decoded, sent, compressed;
#if CC35_VIDEO_PROFILE
    uint32_t profile[ASSET_PROFILE_COUNT];
#endif
} asset_playback_frame_t;
/* Parse the tokens following the video ID in ASSET PLAY. */
bool asset_playback_options(unsigned count, char *const *args, uint32_t *loops, bool *noaudio);
/* One frame, allocation-free. Always drains pending DMA, including on error. */
int asset_playback_frame(asset_video_t *video, asset_pipeline_t *pipeline,
                          const asset_playback_io_t *io, asset_playback_frame_t *stats);
#endif
