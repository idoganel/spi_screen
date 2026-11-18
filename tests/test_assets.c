#include "asset_encode.h"
#include "asset_anim.h"
#include "asset_video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if(!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); exit(1); } } while(0)
static uint32_t asset_test_seed = 0x12345678;
static uint8_t asset_test_random(void)
{
    asset_test_seed ^= asset_test_seed << 13;
    asset_test_seed ^= asset_test_seed >> 17;
    asset_test_seed ^= asset_test_seed << 5;
    return (uint8_t)asset_test_seed;
}

static void asset_test_crc(uint8_t *data, size_t size)
{
    uint32_t count = asset_read_u32(data + 16);
    for(uint32_t i = 0; i < count; ++i) {
        uint8_t *m = data + ASSET_HEADER_SIZE + i * ASSET_ENTRY_SIZE;
        uint32_t off = asset_read_u32(m + 64), n = asset_read_u32(m + 68);
        if(off <= size && n <= size - off) asset_write_u32(m + 72, asset_crc32(data + off, n));
    }
    asset_write_u32(data + 28, asset_pack_crc32(data, size));
}

static void asset_test_bad(const asset_blob_t *good)
{
    asset_pack_t pack;
    for(size_t n = 0; n < good->size; ++n) CHECK(asset_pack_open(&pack, good->data, n) != ASSET_OK);
    CHECK(asset_pack_open(&pack, good->data, (size_t)ASSET_MAX_BYTES + 1U) == ASSET_ERR_BOUNDS);
    CHECK(asset_pack_open(&pack, NULL, good->size) != ASSET_OK);
    uint8_t *data = malloc(good->size);
    CHECK(data != NULL);
    /* Re-sign structural mutations to get beyond the outer CRC guard. */
    static const struct { uint32_t offset, value; } cases[] = {
        {8, 3}, {12, UINT32_MAX}, {16, 257}, {16, UINT32_MAX}, {20, 4}, {24, UINT32_MAX},
        {ASSET_HEADER_SIZE + 32, 0}, {ASSET_HEADER_SIZE + 36, UINT32_MAX},
        {ASSET_HEADER_SIZE + 40, 0}, {ASSET_HEADER_SIZE + 44, UINT32_MAX},
        {ASSET_HEADER_SIZE + 48, 0}, {ASSET_HEADER_SIZE + 52, 0},
        {ASSET_HEADER_SIZE + 56, 99}, {ASSET_HEADER_SIZE + 60, 1},
        {ASSET_HEADER_SIZE + 64, UINT32_MAX}, {ASSET_HEADER_SIZE + 68, UINT32_MAX},
        {ASSET_HEADER_SIZE + 76, 0},
        {ASSET_HEADER_SIZE + ASSET_ENTRY_SIZE, ASSET_SKIP},
        {ASSET_HEADER_SIZE + ASSET_ENTRY_SIZE, 99},
        {ASSET_HEADER_SIZE + ASSET_ENTRY_SIZE + 4, UINT32_MAX},
        {ASSET_HEADER_SIZE + ASSET_ENTRY_SIZE + 8, UINT32_MAX}
    };
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        memcpy(data, good->data, good->size);
        asset_write_u32(data + cases[i].offset, cases[i].value);
        /* Count/offset mutations must not be trusted by this test helper either. */
        if(cases[i].offset >= ASSET_HEADER_SIZE) asset_test_crc(data, good->size);
        else asset_write_u32(data + 28, asset_pack_crc32(data, good->size));
        CHECK(asset_pack_open(&pack, data, good->size) != ASSET_OK);
        CHECK(pack.data == NULL);
    }
    memcpy(data, good->data, good->size);
    memset(data + ASSET_HEADER_SIZE, 'x', 32);
    asset_test_crc(data, good->size);
    CHECK(asset_pack_open(&pack, data, good->size) == ASSET_ERR_ENTRY);
    memcpy(data, good->data, good->size);
    data[good->size - 1] ^= 1;
    CHECK(asset_pack_open(&pack, data, good->size) == ASSET_ERR_CRC);
    /* CRC validates transport, not authenticity: safe decoder must reject bad LZ4. */
    memcpy(data, good->data, good->size);
    uint32_t offset = asset_read_u32(data + ASSET_HEADER_SIZE + 64);
    uint32_t payload = asset_read_u32(data + offset + 8);
    uint32_t compressed = asset_read_u32(data + offset + 4);
    CHECK(asset_read_u32(data + offset) == ASSET_LZ4);
    memset(data + offset + payload, 0xff, compressed);
    asset_test_crc(data, good->size);
    CHECK(asset_pack_open(&pack, data, good->size) == ASSET_OK);
    asset_entry_t e;
    asset_block_t b;
    uint8_t dest[ASSET_BAND_BYTES];
    CHECK(asset_pack_entry(&pack, 0, &e) == ASSET_OK);
    CHECK(asset_entry_block(&e, 0, 0, &b) == ASSET_OK);
    CHECK(asset_block_decode(&b, dest, sizeof(dest)) == ASSET_ERR_DECODE);
    free(data);
}

static asset_blob_t asset_test_roundtrip(uint32_t type, int alpha, int rgba)
{
    uint32_t width = type == ASSET_VIDEO ? 240U : 96U;
    uint32_t height = width, pixels = width * height, bytes = pixels * (alpha ? 3U : 2U);
    uint8_t *rgb = malloc((size_t)pixels * (rgba ? 4U : 3U));
    uint8_t *expected = malloc((size_t)bytes * 4U), *output = malloc(bytes);
    CHECK(rgb != NULL && expected != NULL && output != NULL);
    asset_encoder_t encoder;
    CHECK(asset_encode_begin(&encoder, "test", type, width, height, 30, rgba, alpha, 0, 1));
    uint32_t frames = type == ASSET_IMAGE ? 1U : 4U;
    for(uint32_t f = 0; f < frames; ++f) {
        if(f % 2U == 0) {
            for(uint32_t p = 0; p < pixels; ++p) {
                uint8_t r = f == 0 ? 255 : asset_test_random();
                uint8_t g = f == 0 ? 0 : asset_test_random();
                uint8_t b = f == 0 ? 0 : asset_test_random();
                uint8_t a = f == 0 ? 137 : asset_test_random();
                uint32_t input = p * (rgba ? 4U : 3U);
                rgb[input] = r; rgb[input + 1] = g; rgb[input + 2] = b;
                if(rgba) rgb[input + 3] = a;
                /* Independent rounded RGB565 reference, including plane ordering. */
                uint16_t color = (uint16_t)((((uint32_t)r * 31U + 127U) / 255U << 11) |
                                           (((uint32_t)g * 63U + 127U) / 255U << 5) |
                                           ((uint32_t)b * 31U + 127U) / 255U);
                uint8_t *dest = expected + (size_t)f * bytes;
                dest[p * 2U + (type == ASSET_VIDEO ? 1U : 0U)] = (uint8_t)color;
                dest[p * 2U + (type == ASSET_VIDEO ? 0U : 1U)] = (uint8_t)(color >> 8);
                if(alpha) dest[pixels * 2U + p] = a;
            }
        }
        else memcpy(expected + (size_t)f * bytes, expected + (size_t)(f - 1U) * bytes, bytes);
        CHECK(asset_encode_frame(&encoder, rgb));
    }
    asset_blob_t pack = {0};
    CHECK(asset_encode_finish(&encoder, NULL, &pack));
    asset_encode_destroy(&encoder);
    asset_pack_t parsed;
    asset_entry_t entry;
    CHECK(asset_pack_open(&parsed, pack.data, pack.size) == ASSET_OK);
    CHECK(asset_pack_find(&parsed, "test", &entry) == ASSET_OK);
    CHECK(asset_pack_find(&parsed, "missing", &entry) != ASSET_OK);
    CHECK(asset_pack_find(&parsed, "test", &entry) == ASSET_OK);
    asset_video_t video = {0};
    asset_anim_t anim = {0};
    if(type == ASSET_VIDEO) CHECK(asset_video_begin(&video, &entry) == ASSET_OK);
    else CHECK(asset_anim_begin(&anim, &entry) == ASSET_OK);
    unsigned raw_count = 0, skip_count = 0;
    for(uint32_t f = 0; f < frames; ++f) {
        for(uint32_t b = 0; b < entry.blocks_per_frame; ++b) {
            asset_block_t block;
            CHECK(asset_entry_block(&entry, f, b, &block) == ASSET_OK);
            if(block.codec == ASSET_RAW) ++raw_count;
            if(block.codec == ASSET_SKIP) ++skip_count;
            CHECK((block.codec == ASSET_SKIP) == (f % 2U == 1U));
            if(type == ASSET_VIDEO) {
                uint8_t scratch[ASSET_BAND_BYTES];
                memset(scratch, 0xab, sizeof(scratch));
                CHECK(asset_video_next(&video, scratch, sizeof(scratch), &block) == ASSET_OK);
                if(block.codec == ASSET_SKIP) CHECK(scratch[0] == 0xab && scratch[block.raw_size - 1] == 0xab);
                else memcpy(output + b * ASSET_BAND_BYTES, scratch, block.raw_size);
            }
        }
        if(type != ASSET_VIDEO) CHECK(asset_anim_decode(&anim, f, output, bytes) == ASSET_OK);
        CHECK(memcmp(output, expected + (size_t)f * bytes, bytes) == 0);
    }
    if(frames > 1) CHECK(raw_count > 0 && skip_count == entry.blocks_per_frame * 2U);
    if(type != ASSET_VIDEO) {
        CHECK(asset_anim_decode(&anim, 0, output, bytes) == ASSET_OK);
        CHECK(asset_anim_decode(&anim, frames - 1U, output, bytes) == ASSET_OK);
        CHECK(memcmp(output, expected + (size_t)(frames - 1U) * bytes, bytes) == 0);
        CHECK(asset_anim_decode(&anim, 0, output, bytes - 1U) == ASSET_ERR_ARGUMENT);
    }
    free(rgb); free(expected); free(output);
    return pack;
}

int main(void)
{
    CHECK(asset_crc32("123456789", 9) == 0xcbf43926U);
    asset_blob_t video = asset_test_roundtrip(ASSET_VIDEO, 0, 0);
    asset_test_bad(&video);
    asset_blob_t anim = asset_test_roundtrip(ASSET_ANIM, 0, 0);
    asset_blob_t alpha = asset_test_roundtrip(ASSET_ANIM, 1, 1);
    asset_blob_t image = asset_test_roundtrip(ASSET_IMAGE, 0, 1);
    asset_pack_t previous;
    CHECK(asset_pack_open(&previous, video.data, video.size) == ASSET_OK);
    asset_encoder_t encoder;
    uint8_t rgb[3] = {255, 255, 255};
    CHECK(asset_encode_begin(&encoder, "extra", ASSET_IMAGE, 1, 1, 30, 0, 0, 0, 1));
    CHECK(asset_encode_frame(&encoder, rgb));
    asset_blob_t appended = {0};
    CHECK(asset_encode_finish(&encoder, &previous, &appended));
    asset_pack_t parsed;
    CHECK(asset_pack_open(&parsed, appended.data, appended.size) == ASSET_OK && parsed.count == 2);
    asset_entry_t original, copy;
    CHECK(asset_pack_entry(&previous, 0, &original) == ASSET_OK);
    CHECK(asset_pack_entry(&parsed, 0, &copy) == ASSET_OK);
    CHECK(original.size == copy.size && memcmp(original.data, copy.data, original.size) == 0);
    asset_encode_destroy(&encoder);
    free(video.data); free(anim.data); free(alpha.data); free(image.data); free(appended.data);
    puts("Asset round trips, wire order, alpha plane, SKIP, RAW, seek, append, CRC and malformed inputs PASS");
    return 0;
}
