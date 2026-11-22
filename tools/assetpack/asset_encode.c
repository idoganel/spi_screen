#include "asset_encode.h"
#include "asset_audio.h"
#include "src/libs/lz4/lz4.h"
#include <stdlib.h>
#include <string.h>

static int asset_blob_append(asset_blob_t *blob, const void *data, size_t size)
{
    if(size > ASSET_MAX_BYTES - blob->size) return 0;
    size_t required = blob->size + size;
    if(required > blob->capacity) {
        size_t capacity = required + required / 2U + 1024U;
        void *memory = realloc(blob->data, capacity);
        if(memory == NULL) return 0;
        blob->data = memory;
        blob->capacity = capacity;
    }
    if(size != 0) memcpy(blob->data + blob->size, data, size);
    blob->size = required;
    return 1;
}

static unsigned asset_quantize(unsigned value, unsigned levels, int threshold)
{
    int scaled = (int)(value * levels * 16U / 255U) + threshold;
    if(scaled < 0) scaled = 0;
    unsigned q = (unsigned)scaled / 16U;
    return q > levels ? levels : q;
}

void asset_convert_pixels(uint8_t *dest, const uint8_t *rgb, uint32_t width, uint32_t height,
                          int rgba, int alpha, int wire, int dither)
{
    static const int matrix[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    for(uint32_t y = 0; y < height; ++y) {
        for(uint32_t x = 0; x < width; ++x) {
            uint32_t i = y * width + x;
            const uint8_t *p = rgb + i * (rgba ? 4U : 3U);
            int threshold = dither ? matrix[(y % 4U) * 4U + x % 4U] : 8;
            uint16_t color = (uint16_t)((asset_quantize(p[0], 31, threshold) << 11) |
                                      (asset_quantize(p[1], 63, threshold) << 5) |
                                       asset_quantize(p[2], 31, threshold));
            dest[i * 2U + (wire ? 1U : 0U)] = (uint8_t)color;
            dest[i * 2U + (wire ? 0U : 1U)] = (uint8_t)(color >> 8);
            if(alpha) dest[width * height * 2U + i] = p[3];
        }
    }
}

int asset_encode_begin(asset_encoder_t *encoder, const char *name, uint32_t type,
                       uint32_t width, uint32_t height, uint32_t fps, int rgba,
                       int alpha, int dither, int acceleration)
{
    memset(encoder, 0, sizeof(*encoder));
    if(name == NULL || strlen(name) == 0 || strlen(name) > 31 || width == 0 || (type != ASSET_AUDIO && width > 240) ||
       height == 0 || height > 240 || fps == 0 || fps > 120 || type < ASSET_VIDEO || type > ASSET_AUDIO ||
       (alpha && (!rgba || type == ASSET_VIDEO)) ||
       (type == ASSET_VIDEO && (width != 240 || height != 240 || fps > 30)) ||
       (type == ASSET_AUDIO && ((width != 22050 && width != 44100) || height > 2 || fps > 30))) return 0;
    for(const char *p = name; *p; ++p) {
        if(!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
             (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) return 0;
    }
    asset_entry_t *e = &encoder->entry;
    strcpy(e->name, name);
    e->type = type;
    e->width = width;
    e->height = height;
    e->fps_num = fps;
    e->fps_den = 1;
    e->version = 1;
    e->format = type == ASSET_VIDEO ? ASSET_RGB565_WIRE : (alpha ? ASSET_RGB565A8 : ASSET_RGB565);
    e->frame_bytes = width * height * (alpha ? 3U : 2U);
    e->blocks_per_frame = type == ASSET_VIDEO ? 8U : 1U;
    if (type == ASSET_AUDIO) { e->format = ASSET_PCM16; e->frame_bytes = (width / fps + 1U) * height * 2U; }
    encoder->rgba = rgba;
    encoder->alpha = alpha;
    encoder->dither = dither;
    encoder->acceleration = acceleration;
    encoder->previous = malloc(e->frame_bytes);
    encoder->converted = malloc(e->frame_bytes);
    encoder->scratch = malloc((size_t)LZ4_compressBound((int)e->frame_bytes));
    if(encoder->previous == NULL || encoder->converted == NULL || encoder->scratch == NULL) {
        asset_encode_destroy(encoder);
        return 0;
    }
    return 1;
}

int asset_encode_frame(asset_encoder_t *encoder, const uint8_t *rgb)
{
    asset_entry_t *e = &encoder->entry;
    /* X2: a VIDEO may run to the general 18,000-frame limit (10 min at 30 fps); how much of
     * it fits is each source's byte budget, checked where the pack is loaded. */
    if(e->frames >= 18000 || (e->type == ASSET_IMAGE && e->frames != 0)) return 0;
    asset_convert_pixels(encoder->converted, rgb, e->width, e->height, encoder->rgba,
                         encoder->alpha, e->type == ASSET_VIDEO, encoder->dither);
    for(uint32_t b = 0; b < e->blocks_per_frame; ++b) {
        uint32_t offset = e->type == ASSET_VIDEO ? b * ASSET_BAND_BYTES : 0;
        uint32_t raw = e->type == ASSET_VIDEO ? (b == 7 ? 960U : ASSET_BAND_BYTES) : e->frame_bytes;
        uint8_t descriptor[ASSET_BLOCK_SIZE];
        uint32_t codec = ASSET_SKIP, bytes = 0;
        const uint8_t *data = encoder->converted + offset;
        if(e->frames == 0 || memcmp(data, encoder->previous + offset, raw) != 0) {
            int compressed = LZ4_compress_fast((const char *)data, (char *)encoder->scratch,
                                              (int)raw, LZ4_compressBound((int)raw), encoder->acceleration);
            codec = compressed > 0 && (uint32_t)compressed < raw ? ASSET_LZ4 : ASSET_RAW;
            bytes = codec == ASSET_LZ4 ? (uint32_t)compressed : raw;
            if(codec == ASSET_LZ4) data = encoder->scratch;
        }
        asset_write_u32(descriptor, codec);
        asset_write_u32(descriptor + 4, bytes);
        asset_write_u32(descriptor + 8, (uint32_t)encoder->payload.size);
        if(!asset_blob_append(&encoder->table, descriptor, sizeof(descriptor)) ||
           !asset_blob_append(&encoder->payload, data, bytes)) return 0;
    }
    memcpy(encoder->previous, encoder->converted, e->frame_bytes);
    ++e->frames;
    return 1;
}

int asset_encode_audio(asset_encoder_t *encoder, const int16_t *pcm, uint32_t samples)
{
    asset_entry_t *e = &encoder->entry;
    if (e->type != ASSET_AUDIO || samples != asset_audio_samples(e, e->frames) || e->frames >= 5U * e->fps_num) { return 0; }
    uint8_t descriptor[ASSET_BLOCK_SIZE];
    const void *data = pcm;
    size_t bytes = samples * e->height * 2U;
    if (e->format == ASSET_IMA16) {
        bytes = asset_audio_encode(encoder->scratch, pcm, samples, e->height);
        data = encoder->scratch;
    }
    asset_write_u32(descriptor, e->format == ASSET_PCM16 ? ASSET_RAW : ASSET_ADPCM);
    asset_write_u32(descriptor + 4, (uint32_t)bytes);
    asset_write_u32(descriptor + 8, (uint32_t)encoder->payload.size);
    if (!asset_blob_append(&encoder->table, descriptor, sizeof(descriptor)) ||
        !asset_blob_append(&encoder->payload, data, bytes)) { return 0; }
    ++e->frames;
    return 1;
}

int asset_encode_finish(asset_encoder_t *encoder, const asset_pack_t *existing, asset_blob_t *output)
{
    uint32_t old_count = existing == NULL ? 0 : existing->count;
    if(encoder->entry.frames == 0 || old_count >= ASSET_MAX_ENTRIES) return 0;
    if(existing != NULL) {
        asset_entry_t duplicate;
        if(asset_pack_find(existing, encoder->entry.name, &duplicate) == ASSET_OK) return 0;
    }
    uint32_t manifest = ASSET_HEADER_SIZE + (old_count + 1U) * ASSET_ENTRY_SIZE;
    size_t old_data = existing == NULL ? 0 : existing->size - ASSET_HEADER_SIZE - old_count * ASSET_ENTRY_SIZE;
    size_t total = manifest + old_data + encoder->table.size + encoder->payload.size;
    if(total > ASSET_MAX_BYTES) return 0;
    memset(output, 0, sizeof(*output));
    output->data = calloc(1, total);
    if(output->data == NULL) return 0;
    output->size = output->capacity = total;
    uint8_t *p = output->data;
    memcpy(p, "SPASSET1", 8);
    asset_write_u32(p + 8, encoder->entry.type == ASSET_AUDIO ? 2U : (existing ? asset_read_u32(existing->data + 8) : 1U));
    asset_write_u32(p + 12, (uint32_t)total);
    asset_write_u32(p + 16, old_count + 1U);
    asset_write_u32(p + 20, ASSET_ENTRY_SIZE);
    asset_write_u32(p + 24, ASSET_HEADER_SIZE);
    if(existing != NULL) {
        memcpy(p + ASSET_HEADER_SIZE, existing->data + ASSET_HEADER_SIZE, old_count * ASSET_ENTRY_SIZE);
        memcpy(p + manifest, existing->data + ASSET_HEADER_SIZE + old_count * ASSET_ENTRY_SIZE, old_data);
        for(uint32_t i = 0; i < old_count; ++i) {
            uint8_t *m = p + ASSET_HEADER_SIZE + i * ASSET_ENTRY_SIZE;
            asset_write_u32(m + 64, asset_read_u32(m + 64) + ASSET_ENTRY_SIZE);
        }
    }
    asset_entry_t *e = &encoder->entry;
    uint8_t *m = p + ASSET_HEADER_SIZE + old_count * ASSET_ENTRY_SIZE;
    memcpy(m, e->name, 32);
    asset_write_u32(m + 32, e->type);
    asset_write_u32(m + 36, e->width);
    asset_write_u32(m + 40, e->height);
    asset_write_u32(m + 44, e->frames);
    asset_write_u32(m + 48, e->fps_num);
    asset_write_u32(m + 52, e->fps_den);
    asset_write_u32(m + 56, e->format);
    asset_write_u32(m + 76, e->version);
    uint32_t offset = manifest + (uint32_t)old_data;
    uint32_t size = (uint32_t)(encoder->table.size + encoder->payload.size);
    asset_write_u32(m + 64, offset);
    asset_write_u32(m + 68, size);
    memcpy(p + offset, encoder->table.data, encoder->table.size);
    memcpy(p + offset + encoder->table.size, encoder->payload.data, encoder->payload.size);
    for(size_t i = 0; i < encoder->table.size; i += ASSET_BLOCK_SIZE) {
        uint8_t *d = p + offset + i;
        asset_write_u32(d + 8, asset_read_u32(d + 8) + (uint32_t)encoder->table.size);
    }
    asset_write_u32(m + 72, asset_crc32(p + offset, size));
    asset_write_u32(p + 28, asset_pack_crc32(p, total));
    return 1;
}

void asset_encode_destroy(asset_encoder_t *encoder)
{
    free(encoder->previous);
    free(encoder->converted);
    free(encoder->scratch);
    free(encoder->payload.data);
    free(encoder->table.data);
    memset(encoder, 0, sizeof(*encoder));
}
