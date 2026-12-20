#include "asset_pack.h"
#include "asset_audio.h"
#include "asset_lz4.h"
#include <string.h>

uint32_t asset_read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void asset_write_u32(uint8_t *p, uint32_t value)
{
    for(unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

/* Eight reflected steps with polynomial 0xedb88320 per index. Keep the
 * 1 KiB table in flash so all callers can share it without a RAM copy. */
static const uint32_t asset_crc_byte[256] = {
    0x00000000U, 0x77073096U, 0xee0e612cU, 0x990951baU, 0x076dc419U, 0x706af48fU, 0xe963a535U, 0x9e6495a3U,
    0x0edb8832U, 0x79dcb8a4U, 0xe0d5e91eU, 0x97d2d988U, 0x09b64c2bU, 0x7eb17cbdU, 0xe7b82d07U, 0x90bf1d91U,
    0x1db71064U, 0x6ab020f2U, 0xf3b97148U, 0x84be41deU, 0x1adad47dU, 0x6ddde4ebU, 0xf4d4b551U, 0x83d385c7U,
    0x136c9856U, 0x646ba8c0U, 0xfd62f97aU, 0x8a65c9ecU, 0x14015c4fU, 0x63066cd9U, 0xfa0f3d63U, 0x8d080df5U,
    0x3b6e20c8U, 0x4c69105eU, 0xd56041e4U, 0xa2677172U, 0x3c03e4d1U, 0x4b04d447U, 0xd20d85fdU, 0xa50ab56bU,
    0x35b5a8faU, 0x42b2986cU, 0xdbbbc9d6U, 0xacbcf940U, 0x32d86ce3U, 0x45df5c75U, 0xdcd60dcfU, 0xabd13d59U,
    0x26d930acU, 0x51de003aU, 0xc8d75180U, 0xbfd06116U, 0x21b4f4b5U, 0x56b3c423U, 0xcfba9599U, 0xb8bda50fU,
    0x2802b89eU, 0x5f058808U, 0xc60cd9b2U, 0xb10be924U, 0x2f6f7c87U, 0x58684c11U, 0xc1611dabU, 0xb6662d3dU,
    0x76dc4190U, 0x01db7106U, 0x98d220bcU, 0xefd5102aU, 0x71b18589U, 0x06b6b51fU, 0x9fbfe4a5U, 0xe8b8d433U,
    0x7807c9a2U, 0x0f00f934U, 0x9609a88eU, 0xe10e9818U, 0x7f6a0dbbU, 0x086d3d2dU, 0x91646c97U, 0xe6635c01U,
    0x6b6b51f4U, 0x1c6c6162U, 0x856530d8U, 0xf262004eU, 0x6c0695edU, 0x1b01a57bU, 0x8208f4c1U, 0xf50fc457U,
    0x65b0d9c6U, 0x12b7e950U, 0x8bbeb8eaU, 0xfcb9887cU, 0x62dd1ddfU, 0x15da2d49U, 0x8cd37cf3U, 0xfbd44c65U,
    0x4db26158U, 0x3ab551ceU, 0xa3bc0074U, 0xd4bb30e2U, 0x4adfa541U, 0x3dd895d7U, 0xa4d1c46dU, 0xd3d6f4fbU,
    0x4369e96aU, 0x346ed9fcU, 0xad678846U, 0xda60b8d0U, 0x44042d73U, 0x33031de5U, 0xaa0a4c5fU, 0xdd0d7cc9U,
    0x5005713cU, 0x270241aaU, 0xbe0b1010U, 0xc90c2086U, 0x5768b525U, 0x206f85b3U, 0xb966d409U, 0xce61e49fU,
    0x5edef90eU, 0x29d9c998U, 0xb0d09822U, 0xc7d7a8b4U, 0x59b33d17U, 0x2eb40d81U, 0xb7bd5c3bU, 0xc0ba6cadU,
    0xedb88320U, 0x9abfb3b6U, 0x03b6e20cU, 0x74b1d29aU, 0xead54739U, 0x9dd277afU, 0x04db2615U, 0x73dc1683U,
    0xe3630b12U, 0x94643b84U, 0x0d6d6a3eU, 0x7a6a5aa8U, 0xe40ecf0bU, 0x9309ff9dU, 0x0a00ae27U, 0x7d079eb1U,
    0xf00f9344U, 0x8708a3d2U, 0x1e01f268U, 0x6906c2feU, 0xf762575dU, 0x806567cbU, 0x196c3671U, 0x6e6b06e7U,
    0xfed41b76U, 0x89d32be0U, 0x10da7a5aU, 0x67dd4accU, 0xf9b9df6fU, 0x8ebeeff9U, 0x17b7be43U, 0x60b08ed5U,
    0xd6d6a3e8U, 0xa1d1937eU, 0x38d8c2c4U, 0x4fdff252U, 0xd1bb67f1U, 0xa6bc5767U, 0x3fb506ddU, 0x48b2364bU,
    0xd80d2bdaU, 0xaf0a1b4cU, 0x36034af6U, 0x41047a60U, 0xdf60efc3U, 0xa867df55U, 0x316e8eefU, 0x4669be79U,
    0xcb61b38cU, 0xbc66831aU, 0x256fd2a0U, 0x5268e236U, 0xcc0c7795U, 0xbb0b4703U, 0x220216b9U, 0x5505262fU,
    0xc5ba3bbeU, 0xb2bd0b28U, 0x2bb45a92U, 0x5cb36a04U, 0xc2d7ffa7U, 0xb5d0cf31U, 0x2cd99e8bU, 0x5bdeae1dU,
    0x9b64c2b0U, 0xec63f226U, 0x756aa39cU, 0x026d930aU, 0x9c0906a9U, 0xeb0e363fU, 0x72076785U, 0x05005713U,
    0x95bf4a82U, 0xe2b87a14U, 0x7bb12baeU, 0x0cb61b38U, 0x92d28e9bU, 0xe5d5be0dU, 0x7cdcefb7U, 0x0bdbdf21U,
    0x86d3d2d4U, 0xf1d4e242U, 0x68ddb3f8U, 0x1fda836eU, 0x81be16cdU, 0xf6b9265bU, 0x6fb077e1U, 0x18b74777U,
    0x88085ae6U, 0xff0f6a70U, 0x66063bcaU, 0x11010b5cU, 0x8f659effU, 0xf862ae69U, 0x616bffd3U, 0x166ccf45U,
    0xa00ae278U, 0xd70dd2eeU, 0x4e048354U, 0x3903b3c2U, 0xa7672661U, 0xd06016f7U, 0x4969474dU, 0x3e6e77dbU,
    0xaed16a4aU, 0xd9d65adcU, 0x40df0b66U, 0x37d83bf0U, 0xa9bcae53U, 0xdebb9ec5U, 0x47b2cf7fU, 0x30b5ffe9U,
    0xbdbdf21cU, 0xcabac28aU, 0x53b39330U, 0x24b4a3a6U, 0xbad03605U, 0xcdd70693U, 0x54de5729U, 0x23d967bfU,
    0xb3667a2eU, 0xc4614ab8U, 0x5d681b02U, 0x2a6f2b94U, 0xb40bbe37U, 0xc30c8ea1U, 0x5a05df1bU, 0x2d02ef8dU,
};

static uint32_t asset_crc_update(uint32_t crc, const uint8_t *p, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        crc = (crc >> 8) ^ asset_crc_byte[(crc ^ p[i]) & 255U];
    }
    return crc;
}

uint32_t asset_crc32_update(uint32_t state, const void *data, size_t size)
{
    return asset_crc_update(state, data, size);
}
uint32_t asset_crc32_final(uint32_t state) { return ~state; }

uint32_t asset_crc32(const void *data, size_t size)
{
    return ~asset_crc_update(ASSET_CRC_INIT, data, size);
}

static uint32_t asset_pack_crc_range(uint32_t crc, const uint8_t *p, size_t begin, size_t end)
{
    /* A range may start or end inside the stored CRC field. */
    static const uint8_t zeros[4] = {0};
    if (begin < end && begin < 28) {
        size_t stop = end < 28 ? end : 28;
        crc = asset_crc_update(crc, p + begin, stop - begin);
        begin = stop;
    }
    if (begin < end && begin < 32) {
        size_t stop = end < 32 ? end : 32;
        crc = asset_crc_update(crc, zeros, stop - begin);
        begin = stop;
    }
    if (begin < end) { crc = asset_crc_update(crc, p + begin, end - begin); }
    return crc;
}

uint32_t asset_pack_crc32(const void *data, size_t size)
{
    return ~asset_pack_crc_range(ASSET_CRC_INIT, data, 0, size);
}

/* In reflected CRC32 the high bit represents 1 and shifting right multiplies
 * by x. Reduce with the same polynomial as the byte table. */
static uint32_t asset_crc_multiply(uint32_t a, uint32_t b)
{
    uint32_t result = 0;
    while (a) {
        if (a & 0x80000000U) { result ^= b; }
        a <<= 1;
        b = (b >> 1) ^ ((b & 1U) ? 0xedb88320U : 0);
    }
    return result;
}

static uint32_t asset_crc_combine(uint32_t left, uint32_t right, uint32_t bytes)
{
    /* Shift the finalized prefix by x^(8*bytes). The initial and final
     * complements cancel when adding the finalized suffix. */
    uint32_t power = 0x00800000U; /* x^8 */
    while (bytes) {
        if (bytes & 1U) { left = asset_crc_multiply(power, left); }
        bytes >>= 1;
        if (bytes) { power = asset_crc_multiply(power, power); }
    }
    return left ^ right;
}

static int asset_pack_contiguous(const uint8_t *data, uint32_t count, uint32_t next)
{
    uint32_t size = asset_read_u32(data + 12);
    if (next > size || size > ASSET_MAX_BYTES) { return 0; }
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *m = data + ASSET_HEADER_SIZE + i * ASSET_ENTRY_SIZE;
        uint32_t bytes = asset_read_u32(m + 68);
        if (asset_read_u32(m + 64) != next || !bytes || bytes > size - next) { return 0; }
        next += bytes;
    }
    return next == size;
}

void asset_pack_crc_feed(asset_pack_crcs_t *s, const uint8_t *data, uint32_t begin, uint32_t end)
{
    if (begin < ASSET_HEADER_SIZE) {
        uint32_t stop = end < ASSET_HEADER_SIZE ? end : ASSET_HEADER_SIZE;
        s->whole = ~asset_pack_crc_range(~s->whole, data, begin, stop);
        if (stop < ASSET_HEADER_SIZE) { return; }
        begin = stop;
        uint32_t count = asset_read_u32(data + 16);
        if (!count || count > ASSET_MAX_ENTRIES) { return; }
        s->count = count;
        s->next = ASSET_HEADER_SIZE + count * ASSET_ENTRY_SIZE;
    }
    if (!s->count) { return; }
    if (begin < s->next) {
        uint32_t stop = end < s->next ? end : s->next;
        s->whole = ~asset_crc_update(~s->whole, data + begin, stop - begin);
        if (stop < s->next) { return; }
        /* Only inspect offsets after the last table byte is in storage. */
        if (!asset_pack_contiguous(data, s->count, s->next)) {
            s->count = 0;
            return;
        }
    }
    while (s->next < end && s->index < s->count) {
        const uint8_t *m = data + ASSET_HEADER_SIZE + s->index * ASSET_ENTRY_SIZE;
        if (!s->remaining) {
            s->remaining = asset_read_u32(m + 68);
        }
        uint32_t n = end - s->next;
        if (n > s->remaining) { n = s->remaining; }
        s->entry[s->index] = ~asset_crc_update(~s->entry[s->index], data + s->next, n);
        s->next += n;
        s->remaining -= n;
        if (!s->remaining) {
            s->whole = asset_crc_combine(s->whole, s->entry[s->index], asset_read_u32(m + 68));
            ++s->index;
        }
    }
}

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
    return asset_pack_open_with_crcs(pack, data, size, NULL);
}

asset_error_t asset_pack_open_with_crcs(asset_pack_t *pack, const void *data, size_t size,
                                        const asset_pack_crcs_t *crcs)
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
    uint32_t whole = crcs ? crcs->whole : asset_pack_crc32(data, size);
    if (whole != asset_read_u32(p + 28)) return ASSET_ERR_CRC;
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
        uint32_t crc = crcs ? crcs->entry[i] : asset_crc32(e.data, e.size);
        if (crc != asset_read_u32(m + 72)) return ASSET_ERR_CRC;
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
    /* A zero CRC can be legitimate. Require the stream to have completed
     * every entry before publishing, even if an untouched slot matched. */
    if (crcs && (crcs->index != count || crcs->next != size)) return ASSET_ERR_CRC;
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
    if(block->codec != ASSET_LZ4 || ASSET_LZ4_DECODE((const char *)block->data, output,
       (int)block->size, (int)block->raw_size) != (int)block->raw_size) return ASSET_ERR_DECODE;
    return ASSET_OK;
}

const char *asset_error_string(asset_error_t error)
{
    static const char *const messages[] = {"ok", "argument", "header", "bounds", "crc", "entry", "block", "decode", "io"};
    return (unsigned)error < sizeof(messages) / sizeof(messages[0]) ? messages[error] : "unknown";
}
