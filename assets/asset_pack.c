#include "asset_pack.h"
#include "asset_audio.h"
#include <string.h>

/* The bundled decoder's stable C ABI keeps LVGL headers out of the pack API. */
extern int LZ4_decompress_safe(const char *source, char *dest, int size, int capacity);

uint32_t asset_read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void asset_write_u32(uint8_t *p, uint32_t value)
{
    for(unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

/* Nibble-wise table: about 4x fewer operations per byte than the bit loop, which
 * matters because a retained PSRAM pack is fully re-validated on every boot. */
static const uint32_t asset_crc_nibble[16] = {
    0x00000000U, 0x1db71064U, 0x3b6e20c8U, 0x26d930acU, 0x76dc4190U, 0x6b6b51f4U, 0x4db26158U, 0x5005713cU,
    0xedb88320U, 0xf00f9344U, 0xd6d6a3e8U, 0xcb61b38cU, 0x9b64c2b0U, 0x86d3d2d4U, 0xa00ae278U, 0xbdbdf21cU};

static uint32_t asset_crc_update(uint32_t crc, const uint8_t *p, size_t size)
{
    for(size_t i = 0; i < size; ++i) {
        crc ^= p[i];
        crc = (crc >> 4) ^ asset_crc_nibble[crc & 15U];
        crc = (crc >> 4) ^ asset_crc_nibble[crc & 15U];
    }
    return crc;
}

uint32_t asset_crc32_update(uint32_t state, const void *data, size_t size)
{
    return asset_crc_update(state, data, size);
}
uint32_t asset_crc32_final(uint32_t state) { return ~state; }

static uint32_t asset_crc(const uint8_t *p, size_t size, int pack)
{
    uint32_t crc = UINT32_MAX;
    if(!pack || size <= 28) return ~asset_crc_update(crc, p, size);
    /* Pack mode treats the stored CRC field (bytes 28..31) as zero. */
    static const uint8_t zeros[4] = {0, 0, 0, 0};
    crc = asset_crc_update(crc, p, 28);
    crc = asset_crc_update(crc, zeros, size < 32 ? size - 28 : 4);
    if(size > 32) crc = asset_crc_update(crc, p + 32, size - 32);
    return ~crc;
}

uint32_t asset_crc32(const void *data, size_t size) { return asset_crc(data, size, 0); }
uint32_t asset_pack_crc32(const void *data, size_t size) { return asset_crc(data, size, 1); }

uint32_t asset_entry_decode(const uint8_t *p, asset_entry_t *entry)
{
    memcpy(entry->name, p, 32);
    entry->type = asset_read_u32(p + 32);
    entry->width = asset_read_u32(p + 36);
    entry->height = asset_read_u32(p + 40);
    entry->frames = asset_read_u32(p + 44);
    entry->fps_num = asset_read_u32(p + 48);
    entry->fps_den = asset_read_u32(p + 52);
    entry->format = asset_read_u32(p + 56);
    entry->flags = asset_read_u32(p + 60);
    entry->version = asset_read_u32(p + 76);
    entry->data = NULL;
    entry->size = asset_read_u32(p + 68);
    entry->blocks_per_frame = entry->type == ASSET_VIDEO ? 8U : 1U;
    entry->frame_bytes = entry->width * entry->height * (entry->format == ASSET_RGB565A8 ? 3U : 2U);
    if (entry->type == ASSET_AUDIO && entry->fps_num && entry->width <= 44100 && entry->fps_den <= 10000) {
        entry->frame_bytes = asset_audio_samples(entry, 0) * entry->height * 2U;
    }
    return asset_read_u32(p + 64);
}

asset_error_t asset_pack_entry(const asset_pack_t *pack, uint32_t index, asset_entry_t *entry)
{
    if(pack == NULL || entry == NULL || index >= pack->count) return ASSET_ERR_ARGUMENT;
    entry->data = pack->data + asset_entry_decode(pack->data + ASSET_HEADER_SIZE + index * ASSET_ENTRY_SIZE, entry);
    return ASSET_OK;
}

asset_error_t asset_entry_check(const asset_entry_t *e, uint32_t version)
{
    const char *nul = memchr(e->name, 0, sizeof(e->name));
    if(nul == NULL || nul == e->name) return ASSET_ERR_ENTRY;
    for(const char *s = nul + 1; s < e->name + sizeof(e->name); ++s) {
        if(*s != 0) return ASSET_ERR_ENTRY;
    }
    for(const char *s = e->name; s != nul; ++s) {
        if(!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
             (*s >= '0' && *s <= '9') || *s == '_' || *s == '-')) return ASSET_ERR_ENTRY;
    }
    if(e->type < ASSET_VIDEO || e->type > ASSET_AUDIO || e->width == 0 ||
       (e->type != ASSET_AUDIO && e->width > 240) || e->height == 0 || e->height > 240 || e->frames == 0 || e->frames > 18000 ||
       e->fps_num == 0 || e->fps_num > 120000 || e->fps_den == 0 || e->fps_den > 10000 ||
       (uint64_t)e->fps_num > 120ULL * e->fps_den || e->flags != 0 || e->version == 0)
        return ASSET_ERR_ENTRY;
    if(e->type == ASSET_AUDIO) {
        if (version < 2) { return ASSET_ERR_ENTRY; }
        /* Reject rates before computing frame-to-sample products. */
        if (e->width != 22050 && e->width != 44100) { return ASSET_ERR_ENTRY; }
    }
    else if(e->type == ASSET_VIDEO) {
        /* X2: any length up to the general 18,000 frames (10 min at 30 fps); the
         * 150-frame / 5 s cap was a PSRAM-budget guess, and each source now has its
         * own byte budget. Rate and geometry stay as before. */
        if(e->width != 240 || e->height != 240 || e->format != ASSET_RGB565_WIRE ||
           (uint64_t)e->fps_num > 30ULL * e->fps_den) return ASSET_ERR_ENTRY;
    }
    else if((e->format != ASSET_RGB565 && e->format != ASSET_RGB565A8) ||
            (e->type == ASSET_IMAGE && e->frames != 1)) return ASSET_ERR_ENTRY;
    return ASSET_OK;
}

asset_error_t asset_entry_block(const asset_entry_t *entry, uint32_t frame, uint32_t band,
                                asset_block_t *block)
{
    if(entry == NULL || block == NULL || frame >= entry->frames || band >= entry->blocks_per_frame)
        return ASSET_ERR_ARGUMENT;
    const uint8_t *p = entry->data + (frame * entry->blocks_per_frame + band) * ASSET_BLOCK_SIZE;
    block->codec = asset_read_u32(p);
    block->size = asset_read_u32(p + 4);
    block->data = entry->data + asset_read_u32(p + 8);
    block->raw_size = entry->type == ASSET_VIDEO ? (band == 7U ? 960U : ASSET_BAND_BYTES) : entry->frame_bytes;
    if (entry->type == ASSET_AUDIO) { block->raw_size = asset_audio_samples(entry, frame) * entry->height * 2U; }
    return ASSET_OK;
}

asset_error_t asset_pack_open(asset_pack_t *pack, const void *data, size_t size)
{
    if(pack == NULL) return ASSET_ERR_ARGUMENT;
    memset(pack, 0, sizeof(*pack));
    if(data == NULL || size < ASSET_HEADER_SIZE || size > ASSET_MAX_BYTES) return ASSET_ERR_BOUNDS;
    const uint8_t *p = data;
    if(memcmp(p, "SPASSET1", 8) != 0 || (asset_read_u32(p + 8) != 1 && asset_read_u32(p + 8) != 2) ||
       asset_read_u32(p + 20) != ASSET_ENTRY_SIZE || asset_read_u32(p + 24) != ASSET_HEADER_SIZE)
        return ASSET_ERR_HEADER;
    uint32_t count = asset_read_u32(p + 16);
    if(asset_read_u32(p + 12) != size || count == 0 || count > ASSET_MAX_ENTRIES ||
       ASSET_HEADER_SIZE + count * ASSET_ENTRY_SIZE > size) return ASSET_ERR_BOUNDS;
    if(asset_pack_crc32(data, size) != asset_read_u32(p + 28)) return ASSET_ERR_CRC;
    asset_pack_t candidate = {p, (uint32_t)size, count};
    uint32_t end = ASSET_HEADER_SIZE + count * ASSET_ENTRY_SIZE;
    for(uint32_t i = 0; i < count; ++i) {
        const uint8_t *m = p + ASSET_HEADER_SIZE + i * ASSET_ENTRY_SIZE;
        uint32_t offset = asset_read_u32(m + 64), bytes = asset_read_u32(m + 68);
        if(offset != end || bytes > size - end) return ASSET_ERR_BOUNDS;
        asset_entry_t e;
        asset_pack_entry(&candidate, i, &e);
        asset_error_t entry_error = asset_entry_check(&e, asset_read_u32(p + 8));
        if(entry_error != ASSET_OK) return entry_error;
        for(uint32_t j = 0; j < i; ++j) {
            if(strcmp(e.name, (const char *)(p + ASSET_HEADER_SIZE + j * ASSET_ENTRY_SIZE)) == 0)
                return ASSET_ERR_ENTRY;
        }
        if(asset_crc32(e.data, e.size) != asset_read_u32(m + 72)) return ASSET_ERR_CRC;
        if (e.type == ASSET_AUDIO) {
            asset_error_t error = asset_audio_validate(&e);
            if (error) { return error; }
            end += bytes;
            continue;
        }
        uint32_t blocks = e.frames * e.blocks_per_frame;
        uint32_t cursor = blocks * ASSET_BLOCK_SIZE;
        if(cursor > e.size) return ASSET_ERR_BOUNDS;
        for(uint32_t b = 0; b < blocks; ++b) {
            const uint8_t *d = e.data + b * ASSET_BLOCK_SIZE;
            uint32_t codec = asset_read_u32(d), n = asset_read_u32(d + 4), off = asset_read_u32(d + 8);
            uint32_t raw = e.type == ASSET_VIDEO ? (b % 8 == 7 ? 960U : ASSET_BAND_BYTES) : e.frame_bytes;
            if(off != cursor || n > e.size - cursor) return ASSET_ERR_BOUNDS;
            if(codec == ASSET_SKIP) {
                if(n != 0 || b < e.blocks_per_frame) return ASSET_ERR_BLOCK;
            }
            else if(codec == ASSET_RAW) { if(n != raw) return ASSET_ERR_BLOCK; }
            else if(codec == ASSET_LZ4) { if(n == 0 || n >= raw) return ASSET_ERR_BLOCK; }
            else return ASSET_ERR_BLOCK;
            cursor += n;
        }
        if(cursor != e.size) return ASSET_ERR_BOUNDS;
        end += bytes;
    }
    if(end != size) return ASSET_ERR_BOUNDS;
    for (uint32_t i = 0; i < count; ++i) {
        asset_entry_t a, v;
        asset_pack_entry(&candidate, i, &a);
        if (a.type != ASSET_AUDIO) { continue; }
        size_t n = strlen(a.name), suffix = sizeof(ASSET_AUDIO_SUFFIX) - 1U;
        if (n <= suffix || strcmp(a.name + n - suffix, ASSET_AUDIO_SUFFIX)) { return ASSET_ERR_ENTRY; }
        char id[32];
        memcpy(id, a.name, n - suffix); id[n - suffix] = 0;
        if (asset_pack_find(&candidate, id, &v) || v.type != ASSET_VIDEO || v.frames != a.frames ||
            v.fps_num != a.fps_num || v.fps_den != a.fps_den) { return ASSET_ERR_ENTRY; }
    }
    *pack = candidate;
    return ASSET_OK;
}

asset_error_t asset_pack_find(const asset_pack_t *pack, const char *name, asset_entry_t *entry)
{
    if(pack == NULL || name == NULL || entry == NULL) return ASSET_ERR_ARGUMENT;
    for(uint32_t i = 0; i < pack->count; ++i) {
        asset_pack_entry(pack, i, entry);
        if(strcmp(entry->name, name) == 0) return ASSET_OK;
    }
    return ASSET_ERR_ENTRY;
}

asset_error_t asset_block_decode(const asset_block_t *block, void *output, size_t capacity)
{
    if(block == NULL || output == NULL || capacity < block->raw_size) return ASSET_ERR_ARGUMENT;
    if(block->codec == ASSET_SKIP) return ASSET_OK;
    if(block->codec == ASSET_RAW) {
        memcpy(output, block->data, block->raw_size);
        return ASSET_OK;
    }
    if(block->codec != ASSET_LZ4 || LZ4_decompress_safe((const char *)block->data, output,
       (int)block->size, (int)block->raw_size) != (int)block->raw_size) return ASSET_ERR_DECODE;
    return ASSET_OK;
}

const char *asset_error_string(asset_error_t error)
{
    static const char *const messages[] = {"ok", "argument", "header", "bounds", "crc", "entry", "block", "decode", "io"};
    return (unsigned)error < sizeof(messages) / sizeof(messages[0]) ? messages[error] : "unknown";
}
