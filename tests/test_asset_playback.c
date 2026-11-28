#include "asset_encode.h"
#include "asset_playback.h"
#include "sys_metrics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static uint8_t asset_test_bands[2][ASSET_BAND_BYTES];
static uint8_t asset_test_saved[ASSET_BAND_BYTES];
static const uint8_t *asset_test_active;
static uint32_t asset_test_size, asset_test_calls, asset_test_ticks;
static unsigned asset_test_band, asset_test_failure;
static uint8_t asset_test_panel[240U * 240U * 2U];

static uint32_t asset_test_clock(void *context)
{
    (void)context;
    return ++asset_test_ticks;
}

static int asset_test_wait(void *context)
{
    (void)context;
    if (asset_test_active) {
        /* This sees band n+1 already decoded; n must still be unchanged. */
        CHECK(memcmp(asset_test_active, asset_test_saved, asset_test_size) == 0);
        memcpy(asset_test_panel + asset_test_band * ASSET_BAND_BYTES, asset_test_active, asset_test_size);
        asset_test_active = NULL;
    }
    return 0;
}

static int asset_test_send(void *context, unsigned band, const void *pixels, uint32_t bytes)
{
    (void)context;
    CHECK(!asset_test_active);
    if (++asset_test_calls == asset_test_failure) { return -1; }
    asset_test_active = pixels;
    asset_test_size = bytes;
    asset_test_band = band;
    memcpy(asset_test_saved, pixels, bytes);
    return 0;
}

int main(void)
{
    uint32_t loops;
    bool noaudio;
    char *silent[] = {"NoAudio"};
    char *repeat[] = {"5", "noaudio"};
    char *zero[] = {"0", "noaudio"};
    char *excess[] = {"1001"};
    char *extra[] = {"5", "noaudio", "extra"};
    char *junk[] = {"5", "noaudiox"};
    CHECK(asset_playback_options(0, NULL, &loops, &noaudio) && loops == 1 && !noaudio);
    CHECK(asset_playback_options(1, repeat, &loops, &noaudio) && loops == 5 && !noaudio);
    CHECK(asset_playback_options(1, silent, &loops, &noaudio) && loops == 1 && noaudio);
    CHECK(asset_playback_options(2, repeat, &loops, &noaudio) && loops == 5 && noaudio);
    CHECK(!asset_playback_options(2, zero, &loops, &noaudio));
    CHECK(!asset_playback_options(1, excess, &loops, &noaudio));
    CHECK(!asset_playback_options(3, extra, &loops, &noaudio));
    CHECK(!asset_playback_options(2, junk, &loops, &noaudio));

    uint8_t *rgb = calloc(240U * 240U, 3);
    uint8_t *expected = malloc(240U * 240U * 2U);
    CHECK(rgb && expected);
    asset_encoder_t encoder;
    asset_blob_t blob = {0};
    CHECK(asset_encode_begin(&encoder, "test", ASSET_VIDEO, 240, 240, 30, 0, 0, 0, 1));
    CHECK(asset_encode_frame(&encoder, rgb));
    CHECK(asset_encode_frame(&encoder, rgb)); /* Eight SKIPs. */
    memset(rgb + 240U * 34U * 3U, 255, 240U * 34U * 3U); /* Only band one changes. */
    CHECK(asset_encode_frame(&encoder, rgb));
    CHECK(asset_encode_finish(&encoder, NULL, &blob));
    asset_pack_t pack;
    asset_entry_t entry;
    CHECK(!asset_pack_open(&pack, blob.data, blob.size));
    CHECK(!asset_pack_entry(&pack, 0, &entry));
    asset_video_t video;
    asset_pipeline_t pipeline;
    asset_playback_frame_t stats;
    asset_playback_io_t io = {{asset_test_bands[0], asset_test_bands[1]},
        asset_test_clock, asset_test_wait, asset_test_send, NULL};
    asset_pipeline_begin(&pipeline);
    asset_test_ticks = UINT32_MAX - 5;
    CHECK(!asset_video_begin(&video, &entry));
    CHECK(!asset_playback_frame(&video, &pipeline, &io, &stats));
    CHECK(asset_test_calls == 8 && stats.sent == 115200 && !asset_test_active);
    uint32_t previous = 23000;
    CHECK(asset_frame_presented(stats.sent, previous, asset_frame_deadline(1, 30, 1)));
    CHECK(!asset_playback_frame(&video, &pipeline, &io, &stats));
    CHECK(asset_test_calls == 8 && !stats.sent && !stats.decoded && !stats.decode);
    uint64_t slot = asset_frame_deadline(2, 30, 1);
    CHECK(!asset_frame_presented(stats.sent, 33334, slot));
    CHECK(asset_frame_presented(stats.sent, slot, slot));
    CHECK(asset_frame_presented(stats.sent, slot + 100, slot));
    sys_gaps_t gaps = {0};
    sys_gaps_add(&gaps, (uint32_t)slot - previous);
    previous = (uint32_t)slot;
    CHECK(!asset_playback_frame(&video, &pipeline, &io, &stats));
    CHECK(asset_test_calls == 9 && stats.sent == ASSET_BAND_BYTES);
    uint32_t completion = previous + 4000;
    CHECK(asset_frame_presented(stats.sent, completion, asset_frame_deadline(3, 30, 1)));
    sys_gaps_add(&gaps, completion - previous);
    CHECK(gaps.periods.count == 2 && gaps.periods.over50 == 0 && gaps.max == 43667);
    asset_convert_pixels(expected, rgb, 240, 240, 0, 0, 1, 0);
    CHECK(!memcmp(expected, asset_test_panel, 115200));
    /* Loop rewind restores all bands, then an injected send failure drains. */
    CHECK(!asset_video_begin(&video, &entry));
    CHECK(!asset_playback_frame(&video, &pipeline, &io, &stats));
    for (unsigned i = 0; i < 115200; ++i) { CHECK(asset_test_panel[i] == 0); }
    CHECK(!asset_video_begin(&video, &entry));
    asset_test_failure = asset_test_calls + 2;
    CHECK(asset_playback_frame(&video, &pipeline, &io, &stats) == -2);
    CHECK(!asset_test_active && !pipeline.pending);

    uint8_t *received = malloc(blob.size);
    CHECK(received);
    asset_upload_t upload;
    CHECK(!asset_upload_begin(&upload, received, (uint32_t)blob.size, (uint32_t)blob.size,
        asset_crc32(blob.data, blob.size)));
    uint32_t seq = 0;
    for (uint32_t offset = 0; offset < blob.size;) {
        uint32_t n = (uint32_t)blob.size - offset;
        if (n > ASSET_UPLOAD_CHUNK) { n = ASSET_UPLOAD_CHUNK; }
        CHECK(!asset_upload_chunk(&upload, seq++, blob.data + offset, n, asset_crc32(blob.data + offset, n)));
        offset += n;
    }
    CHECK(!asset_upload_finish(&upload, &pack) && pack.count == 1);
    received[blob.size - 1] ^= 1;
    CHECK(asset_upload_finish(&upload, &pack) == ASSET_ERR_CRC && !pack.count);
    asset_encode_destroy(&encoder);
    free(received); free(blob.data); free(rgb); free(expected);
    puts("playback PASS: live DMA ownership, SKIP windows and gap accounting, loop rewind, failure drain, validated upload");
    return 0;
}
