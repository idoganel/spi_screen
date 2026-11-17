#include "asset_playback.h"
#include <string.h>

int asset_playback_frame(asset_video_t *video, asset_pipeline_t *pipeline,
                          const asset_playback_io_t *io, asset_playback_frame_t *stats)
{
    int result = 0;
    memset(stats, 0, sizeof(*stats));
    for (unsigned band = 0; band < 8; ++band) {
        uint8_t *buffer = io->buffers[asset_pipeline_buffer(pipeline)];
        asset_block_t block;
        uint32_t start = io->clock(io->context);
        asset_error_t error = asset_video_next(video, buffer, ASSET_BAND_BYTES, &block);
        uint32_t elapsed = io->clock(io->context) - start;
        if (error) { result = -1; break; }
        if (block.codec == ASSET_SKIP) { continue; }
        stats->decode += elapsed;
        stats->decoded += block.raw_size;
        stats->compressed += block.size;
        /* The next decode uses the free band before waiting for DMA. */
        start = io->clock(io->context);
        int wait_error = io->wait(io->context);
        stats->wait += io->clock(io->context) - start;
        if (wait_error || io->send(io->context, band, buffer, block.raw_size)) { result = -2; break; }
        asset_pipeline_sent(pipeline);
        stats->sent += block.raw_size;
    }
    uint32_t start = io->clock(io->context);
    if (io->wait(io->context)) { result = -2; }
    stats->wait += io->clock(io->context) - start;
    pipeline->pending = 0;
    return result;
}
