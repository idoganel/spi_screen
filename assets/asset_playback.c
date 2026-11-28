#include "asset_playback.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

bool asset_playback_options(unsigned count, char *const *args, uint32_t *loops, bool *noaudio)
{
    *loops = 1;
    *noaudio = false;
    if (count && isdigit((unsigned char)args[0][0])) {
        char *end;
        unsigned long value = strtoul(args[0], &end, 10);
        if (*end || value == 0 || value > 1000) { return false; }
        *loops = (uint32_t)value;
        ++args;
        --count;
    }
    if (count == 0) { return true; }
    if (count != 1) { return false; }
    const char *token = args[0];
    for (const char *expected = "noaudio"; *expected; ++expected, ++token) {
        if (tolower((unsigned char)*token) != *expected) { return false; }
    }
    *noaudio = *token == '\0';
    return *noaudio;
}

int asset_playback_frame(asset_video_t *video, asset_pipeline_t *pipeline,
                          const asset_playback_io_t *io, asset_playback_frame_t *stats)
{
    int result = 0;
    memset(stats, 0, sizeof(*stats));
    for (unsigned band = 0; band < 8; ++band) {
        uint8_t *buffer = io->buffers[asset_pipeline_buffer(pipeline)];
        asset_block_t block;
        uint32_t start = io->clock(io->context);
#if CC35_VIDEO_PROFILE || CC35_VIDEO_PREFETCH
        asset_error_t error = asset_entry_block(video->entry, video->frame, video->band, &block);
        if (error) { result = -1; break; }
#if CC35_VIDEO_PREFETCH
#if CC35_VIDEO_PROFILE
        uint32_t copy_start = io->clock(io->context);
#endif
        if (io->prepare) { io->prepare(video->entry, video->frame, video->band, &block); }
#if CC35_VIDEO_PROFILE
        uint32_t copy_end = io->clock(io->context);
        stats->profile[ASSET_PROFILE_PREFETCH] += copy_end - copy_start;
        uint32_t decode_start = block.codec == ASSET_LZ4 ? copy_end : start + (copy_end - copy_start);
#endif
#elif CC35_VIDEO_PROFILE
        uint32_t decode_start = block.codec == ASSET_LZ4 ? io->clock(io->context) : start;
#endif
        error = asset_block_decode(&block, buffer, ASSET_BAND_BYTES);
        if (!error && ++video->band == 8) { video->band = 0; ++video->frame; }
#else
        asset_error_t error = asset_video_next(video, buffer, ASSET_BAND_BYTES, &block);
#endif
        uint32_t elapsed = io->clock(io->context) - start;
        if (error) { result = -1; break; }
#if CC35_VIDEO_PROFILE
        stats->profile[block.codec == ASSET_LZ4 ? ASSET_PROFILE_LZ4 : ASSET_PROFILE_SKIP_RAW] +=
            elapsed - (decode_start - start);
#endif
        if (block.codec == ASSET_SKIP) { continue; }
        stats->decode += elapsed;
        stats->decoded += block.raw_size;
        stats->compressed += block.size;
#if CC35_VIDEO_XFER == 1
#if CC35_VIDEO_PROFILE
        uint32_t swap_start = io->clock(io->context);
#endif
        io->swap(buffer, block.raw_size);
#if CC35_VIDEO_PROFILE
        stats->profile[ASSET_PROFILE_SWAP] += io->clock(io->context) - swap_start;
#endif
#endif
        /* The next decode uses the free band before waiting for DMA. */
        start = io->clock(io->context);
        int wait_error = io->wait(io->context);
        stats->wait += io->clock(io->context) - start;
#if CC35_VIDEO_PROFILE
        uint32_t send_start = io->clock(io->context);
#endif
        if (wait_error || io->send(io->context, band, buffer, block.raw_size)) { result = -2; break; }
#if CC35_VIDEO_PROFILE
        stats->profile[ASSET_PROFILE_HANDOFF] += io->clock(io->context) - send_start;
#endif
        asset_pipeline_sent(pipeline);
        stats->sent += block.raw_size;
    }
    uint32_t start = io->clock(io->context);
    if (io->wait(io->context)) { result = -2; }
    stats->wait += io->clock(io->context) - start;
#if CC35_VIDEO_PROFILE
    stats->profile[ASSET_PROFILE_SPI_WAIT] = stats->wait;
#endif
#if CC35_VIDEO_PREFETCH
    if (io->finish) { io->finish(); }
#endif
    pipeline->pending = 0;
    return result;
}
