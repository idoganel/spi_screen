#ifndef ASSET_XFIXTURE_H
#define ASSET_XFIXTURE_H
/* X2 host fixtures: a multi-second VIDEO pack whose frames exercise every codec
 * (LZ4 bands, RAW noise bands, SKIP bands, whole-frame SKIPs), and a PCM audio track
 * for the linkage rules. Included by tests only. */
#include "asset_encode.h"
#include "asset_audio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static uint32_t xfixture_random(uint32_t *state)
{
    *state ^= *state << 13; *state ^= *state >> 17; *state ^= *state << 5;
    return *state;
}

/* One call per frame, in order. `rgb` persists between calls: bands that are not
 * touched stay identical, which is what produces SKIP blocks. */
static void xfixture_frame(uint8_t *rgb, uint32_t f, uint32_t *random)
{
    if (f == 0) {
        for (uint32_t y = 0; y < 240; ++y) {
            for (uint32_t x = 0; x < 240; ++x) {
                uint8_t *p = rgb + (y * 240U + x) * 3U;
                /* Flat tiles: compresses like UI graphics, so the fixture stays small. */
                p[0] = (uint8_t)((x / 30U) * 32U); p[1] = (uint8_t)((y / 20U) * 20U); p[2] = (uint8_t)((x / 30U + y / 20U) * 16U);
            }
        }
        return;
    }
    if (f % 7U == 3U) { return; }                       /* whole frame identical: eight SKIPs */
    /* Moving square: touches bands 2 and 3 only. */
    uint32_t old_x = ((f - 1U) * 7U) % 216U, new_x = (f * 7U) % 216U;
    for (uint32_t y = 100; y < 124; ++y) {
        for (uint32_t x = 0; x < 24; ++x) {
            uint8_t *p = rgb + (y * 240U + old_x + x) * 3U;
            uint32_t ox = old_x + x;
            p[0] = (uint8_t)((ox / 30U) * 32U); p[1] = (uint8_t)((y / 20U) * 20U); p[2] = (uint8_t)((ox / 30U + y / 20U) * 16U);
            p = rgb + (y * 240U + new_x + x) * 3U;
            p[0] = 255; p[1] = (uint8_t)(f * 5U); p[2] = 16;
        }
    }
    if (f % 5U == 0U) {                                 /* one incompressible band: RAW */
        uint32_t band = (f / 5U) % 8U, first = band * 34U, rows = band == 7U ? 2U : 34U;
        for (uint32_t i = 0; i < rows * 240U * 3U; ++i) { rgb[first * 240U * 3U + i] = (uint8_t)xfixture_random(random); }
    }
}

static asset_blob_t xfixture_video(const char *name, uint32_t frames, uint32_t fps)
{
    static uint8_t rgb[240U * 240U * 3U];
    uint32_t random = 0x2468ace1U;
    asset_encoder_t encoder;
    asset_blob_t blob = {0};
    CHECK(asset_encode_begin(&encoder, name, ASSET_VIDEO, 240, 240, fps, 0, 0, 0, 1));
    for (uint32_t f = 0; f < frames; ++f) {
        xfixture_frame(rgb, f, &random);
        CHECK(asset_encode_frame(&encoder, rgb));
    }
    CHECK(asset_encode_finish(&encoder, NULL, &blob));
    asset_encode_destroy(&encoder);
    return blob;
}

/* Appends a PCM16 stereo track `<name>_audio` for every frame of the VIDEO `name`. */
static asset_blob_t xfixture_with_audio(const asset_blob_t *video, const char *name, uint32_t frames, uint32_t fps)
{
    asset_pack_t pack;
    asset_encoder_t encoder;
    asset_blob_t result = {0};
    char audio[40];
    CHECK(asset_pack_open(&pack, video->data, video->size) == ASSET_OK);
    snprintf(audio, sizeof(audio), "%s_audio", name);
    CHECK(asset_encode_begin(&encoder, audio, ASSET_AUDIO, 22050, 2, fps, 0, 0, 0, 1));
    for (uint32_t f = 0; f < frames; ++f) {
        uint32_t samples = asset_audio_samples(&encoder.entry, f);
        int16_t *pcm = malloc((size_t)samples * 2U * sizeof(*pcm));
        CHECK(pcm);
        for (uint32_t i = 0; i < samples * 2U; ++i) { pcm[i] = (int16_t)((f * 977U + i * 131U) & 0x3fffU); }
        CHECK(asset_encode_audio(&encoder, pcm, samples));
        free(pcm);
    }
    CHECK(asset_encode_finish(&encoder, &pack, &result));
    asset_encode_destroy(&encoder);
    return result;
}

/* Re-sign a pack after a deliberate edit, as the encoder would have. */
static void xfixture_sign(uint8_t *p)
{
    uint32_t count = asset_read_u32(p + 16);
    uint32_t size = asset_read_u32(p + 12);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *m = p + 32U + i * 80U;
        uint32_t offset = asset_read_u32(m + 64), bytes = asset_read_u32(m + 68);
        /* A deliberately broken region keeps its old CRC: the test wants the pack's
         * own bounds check to fire, not a read outside the buffer. */
        if (offset <= size && bytes <= size - offset) { asset_write_u32(m + 72, asset_crc32(p + offset, bytes)); }
    }
    asset_write_u32(p + 28, asset_pack_crc32(p, asset_read_u32(p + 12)));
}
#endif
