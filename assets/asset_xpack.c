#include "asset_xpack.h"
#include "asset_audio.h"
#include <string.h>

static int xpack_read(const asset_reader_t *r, uint32_t offset, void *dst, size_t bytes)
{
    return r->read(r->context, offset, dst, bytes);
}

asset_error_t asset_xpack_header(const asset_reader_t *r, uint32_t size, asset_xpack_t *pack)
{
    uint8_t h[ASSET_HEADER_SIZE];
    if (pack == NULL) { return ASSET_ERR_ARGUMENT; }
    memset(pack, 0, sizeof(*pack));
    if (r == NULL || r->read == NULL) { return ASSET_ERR_ARGUMENT; }
    if (size < ASSET_HEADER_SIZE || size > ASSET_MAX_BYTES) { return ASSET_ERR_BOUNDS; }
    if (xpack_read(r, 0, h, sizeof(h))) { return ASSET_ERR_IO; }
    uint32_t version = asset_read_u32(h + 8), count = asset_read_u32(h + 16);
    if (memcmp(h, "SPASSET1", 8) != 0 || (version != 1 && version != 2) ||
        asset_read_u32(h + 20) != ASSET_ENTRY_SIZE || asset_read_u32(h + 24) != ASSET_HEADER_SIZE) {
        return ASSET_ERR_HEADER;
    }
    if (asset_read_u32(h + 12) != size || count == 0 || count > ASSET_MAX_ENTRIES ||
        ASSET_HEADER_SIZE + count * ASSET_ENTRY_SIZE > size) { return ASSET_ERR_BOUNDS; }
    pack->size = size;
    pack->count = count;
    pack->crc = asset_read_u32(h + 28);
    pack->version = version;
    return ASSET_OK;
}

asset_error_t asset_xpack_manifest(const asset_reader_t *r, const asset_xpack_t *pack,
                                   uint8_t *scratch, size_t scratch_bytes)
{
    if (r == NULL || r->read == NULL || pack == NULL || scratch == NULL || pack->count == 0 ||
        pack->count > ASSET_MAX_ENTRIES) { return ASSET_ERR_ARGUMENT; }
    uint32_t manifest_bytes = pack->count * ASSET_ENTRY_SIZE;
    if (scratch_bytes < manifest_bytes) { return ASSET_ERR_ARGUMENT; }
    if (xpack_read(r, ASSET_HEADER_SIZE, scratch, manifest_bytes)) { return ASSET_ERR_IO; }
    uint32_t end = ASSET_HEADER_SIZE + manifest_bytes;
    for (uint32_t i = 0; i < pack->count; ++i) {
        const uint8_t *m = scratch + i * ASSET_ENTRY_SIZE;
        asset_entry_t e;
        uint32_t offset = asset_entry_decode(m, &e);
        /* Same order as asset_pack_open: canonical offset, then the record itself. */
        if (offset != end || e.size > pack->size - end) { return ASSET_ERR_BOUNDS; }
        asset_error_t error = asset_entry_check(&e, pack->version);
        if (error != ASSET_OK) { return error; }
        for (uint32_t j = 0; j < i; ++j) {
            if (strcmp(e.name, (const char *)(scratch + j * ASSET_ENTRY_SIZE)) == 0) { return ASSET_ERR_ENTRY; }
        }
        end += e.size;
    }
    if (end != pack->size) { return ASSET_ERR_BOUNDS; }
    for (uint32_t i = 0; i < pack->count; ++i) {
        asset_entry_t a;
        (void)asset_entry_decode(scratch + i * ASSET_ENTRY_SIZE, &a);
        if (a.type != ASSET_AUDIO) { continue; }
        size_t n = strlen(a.name), suffix = sizeof(ASSET_AUDIO_SUFFIX) - 1U;
        if (n <= suffix || strcmp(a.name + n - suffix, ASSET_AUDIO_SUFFIX)) { return ASSET_ERR_ENTRY; }
        char id[32];
        memcpy(id, a.name, n - suffix);
        id[n - suffix] = 0;
        int linked = 0;
        for (uint32_t j = 0; j < pack->count && !linked; ++j) {
            asset_entry_t v;
            (void)asset_entry_decode(scratch + j * ASSET_ENTRY_SIZE, &v);
            linked = strcmp(v.name, id) == 0 && v.type == ASSET_VIDEO && v.frames == a.frames &&
                v.fps_num == a.fps_num && v.fps_den == a.fps_den;
        }
        if (!linked) { return ASSET_ERR_ENTRY; }
    }
    return ASSET_OK;
}

asset_error_t asset_xpack_entry(const asset_reader_t *r, const asset_xpack_t *pack,
                                uint32_t index, asset_xentry_t *x)
{
    uint8_t m[ASSET_ENTRY_SIZE];
    if (r == NULL || r->read == NULL || pack == NULL || x == NULL || index >= pack->count) { return ASSET_ERR_ARGUMENT; }
    if (xpack_read(r, ASSET_HEADER_SIZE + index * ASSET_ENTRY_SIZE, m, sizeof(m))) { return ASSET_ERR_IO; }
    memset(x, 0, sizeof(*x));
    x->offset = asset_entry_decode(m, &x->entry);
    x->crc = asset_read_u32(m + 72);
    uint32_t first = ASSET_HEADER_SIZE + pack->count * ASSET_ENTRY_SIZE;
    if (x->offset < first || x->offset > pack->size || x->entry.size > pack->size - x->offset) { return ASSET_ERR_BOUNDS; }
    return asset_entry_check(&x->entry, pack->version);
}

asset_error_t asset_xpack_find(const asset_reader_t *r, const asset_xpack_t *pack,
                               const char *name, asset_xentry_t *x)
{
    if (name == NULL || pack == NULL) { return ASSET_ERR_ARGUMENT; }
    for (uint32_t i = 0; i < pack->count; ++i) {
        asset_error_t error = asset_xpack_entry(r, pack, i, x);
        if (error != ASSET_OK) { return error; }
        if (strcmp(x->entry.name, name) == 0) { return ASSET_OK; }
    }
    return ASSET_ERR_ENTRY;
}

/* The pack CRC treats its own field (bytes 28..31) as zero, wherever a window cuts it. */
static uint32_t xpack_pack_crc(uint32_t state, uint32_t position, const uint8_t *p, size_t n)
{
    static const uint8_t zeros[4] = {0, 0, 0, 0};
    if (position >= 32 || (size_t)position + n <= 28) { return asset_crc32_update(state, p, n); }
    size_t head = position < 28 ? 28 - position : 0;
    size_t field_begin = (size_t)position + head;
    size_t field_end = (size_t)position + n < 32 ? (size_t)position + n : 32;
    size_t skipped = field_end - field_begin;
    state = asset_crc32_update(state, p, head);
    state = asset_crc32_update(state, zeros, skipped);
    return asset_crc32_update(state, p + head + skipped, n - head - skipped);
}

static void xpack_bounds(const uint8_t *manifest, uint32_t index, uint32_t *offset, uint32_t *end, uint32_t *crc)
{
    const uint8_t *m = manifest + index * ASSET_ENTRY_SIZE;
    *offset = asset_read_u32(m + 64);
    *end = *offset + asset_read_u32(m + 68);
    *crc = asset_read_u32(m + 72);
}

/* Same rules as the block loop in asset_pack_open, over a windowed descriptor table. */
static asset_error_t xpack_check_table(const asset_reader_t *r, const asset_xentry_t *x,
                                       uint8_t *window, size_t window_bytes)
{
    const asset_entry_t *e = &x->entry;
    uint32_t blocks = e->frames * e->blocks_per_frame;
    uint32_t cursor = blocks * ASSET_BLOCK_SIZE;
    uint32_t per_read = (uint32_t)(window_bytes / ASSET_BLOCK_SIZE);
    if (cursor > e->size) { return ASSET_ERR_BOUNDS; }
    for (uint32_t b = 0; b < blocks;) {
        uint32_t take = blocks - b < per_read ? blocks - b : per_read;
        if (xpack_read(r, x->offset + b * ASSET_BLOCK_SIZE, window, (size_t)take * ASSET_BLOCK_SIZE)) { return ASSET_ERR_IO; }
        for (uint32_t k = 0; k < take; ++k, ++b) {
            const uint8_t *d = window + k * ASSET_BLOCK_SIZE;
            uint32_t codec = asset_read_u32(d), n = asset_read_u32(d + 4), off = asset_read_u32(d + 8);
            uint32_t raw = e->type == ASSET_VIDEO ? (b % 8 == 7 ? 960U : ASSET_BAND_BYTES) : e->frame_bytes;
            if (off != cursor || n > e->size - cursor) { return ASSET_ERR_BOUNDS; }
            if (codec == ASSET_SKIP) {
                if (n != 0 || b < e->blocks_per_frame) { return ASSET_ERR_BLOCK; }
            } else if (codec == ASSET_RAW) {
                if (n != raw) { return ASSET_ERR_BLOCK; }
            } else if (codec == ASSET_LZ4) {
                if (n == 0 || n >= raw) { return ASSET_ERR_BLOCK; }
            } else { return ASSET_ERR_BLOCK; }
            cursor += n;
        }
    }
    return cursor == e->size ? ASSET_OK : ASSET_ERR_BOUNDS;
}

/* asset_audio_validate() reads the block data in place; this reads the few bytes it needs. */
static asset_error_t xpack_check_audio(const asset_reader_t *r, const asset_xentry_t *x)
{
    const asset_entry_t *e = &x->entry;
    if (asset_audio_check_fields(e)) { return ASSET_ERR_ENTRY; }
    uint32_t cursor = e->frames * ASSET_BLOCK_SIZE;
    if (cursor > e->size) { return ASSET_ERR_BOUNDS; }
    for (uint32_t f = 0; f < e->frames; ++f) {
        uint8_t d[ASSET_BLOCK_SIZE];
        if (xpack_read(r, x->offset + f * ASSET_BLOCK_SIZE, d, sizeof(d))) { return ASSET_ERR_IO; }
        uint32_t count = asset_audio_samples(e, f);
        uint32_t bytes = asset_audio_stored(count, e->height, e->format);
        uint32_t codec = e->format == ASSET_PCM16 ? ASSET_RAW : ASSET_ADPCM;
        if (asset_read_u32(d + 8) != cursor || bytes > e->size - cursor) { return ASSET_ERR_BOUNDS; }
        if (asset_read_u32(d + 4) != bytes || asset_read_u32(d) != codec) { return ASSET_ERR_BLOCK; }
        if (codec == ASSET_ADPCM) {
            uint8_t header[8], last = 0;
            if (xpack_read(r, x->offset + cursor, header, e->height * 4U)) { return ASSET_ERR_IO; }
            for (uint32_t c = 0; c < e->height; ++c) {
                if (header[c * 4U + 2U] > 88 || header[c * 4U + 3U]) { return ASSET_ERR_BLOCK; }
            }
            if (((count - 1U) * e->height & 1U)) {
                if (xpack_read(r, x->offset + cursor + bytes - 1U, &last, 1)) { return ASSET_ERR_IO; }
                if (last & 0xf0U) { return ASSET_ERR_BLOCK; }
            }
        }
        cursor += bytes;
    }
    return cursor == e->size ? ASSET_OK : ASSET_ERR_BOUNDS;
}

asset_error_t asset_xpack_scan(const asset_reader_t *r, const asset_xpack_t *pack,
                               const uint8_t *manifest, void *window, size_t window_bytes,
                               unsigned flags, asset_xscan_t *result)
{
    if (r == NULL || r->read == NULL || pack == NULL || manifest == NULL || window == NULL ||
        window_bytes < 1024 || result == NULL) { return ASSET_ERR_ARGUMENT; }
    uint8_t *w = window;
    uint32_t pack_state = ASSET_CRC_INIT, plain_state = ASSET_CRC_INIT, entry_state = ASSET_CRC_INIT;
    uint32_t index = 0, entry_begin = 0, entry_end = 0, entry_crc = 0;
    /* A checksum mismatch does not stop the pass: the caller wants the ordinary CRC of
     * everything read to tell a flash/transfer fault from a bad pack. */
    asset_error_t deferred = ASSET_OK;
    result->plain_crc = 0;
    if (flags & ASSET_XSCAN_ENTRIES) { xpack_bounds(manifest, 0, &entry_begin, &entry_end, &entry_crc); }
    for (uint32_t position = 0; position < pack->size;) {
        size_t n = window_bytes < pack->size - position ? window_bytes : pack->size - position;
        if (xpack_read(r, position, w, n)) { return ASSET_ERR_IO; }
        if (flags & ASSET_XSCAN_PACK_CRC) { pack_state = xpack_pack_crc(pack_state, position, w, n); }
        if (flags & ASSET_XSCAN_PLAIN_CRC) { plain_state = asset_crc32_update(plain_state, w, n); }
        for (size_t s = 0; (flags & ASSET_XSCAN_ENTRIES) && s < n && index < pack->count;) {
            uint32_t at = position + (uint32_t)s;
            if (at < entry_begin) {
                /* Header and manifest bytes belong to no entry. */
                uint32_t gap = entry_begin - at;
                s += gap < n - s ? gap : n - s;
                continue;
            }
            uint32_t left = entry_end - at;
            size_t take = left < n - s ? left : n - s;
            entry_state = asset_crc32_update(entry_state, w + s, take);
            s += take;
            if (position + (uint32_t)s == entry_end) {
                if (asset_crc32_final(entry_state) != entry_crc) { deferred = ASSET_ERR_CRC; }
                entry_state = ASSET_CRC_INIT;
                if (++index < pack->count) { xpack_bounds(manifest, index, &entry_begin, &entry_end, &entry_crc); }
            }
        }
        position += (uint32_t)n;
    }
    /* Empty entries at the very end consume no bytes. */
    while ((flags & ASSET_XSCAN_ENTRIES) && index < pack->count) {
        if (entry_begin != pack->size || entry_end != pack->size) { return ASSET_ERR_BOUNDS; }
        if (asset_crc32_final(entry_state) != entry_crc) { deferred = ASSET_ERR_CRC; }
        entry_state = ASSET_CRC_INIT;
        if (++index < pack->count) { xpack_bounds(manifest, index, &entry_begin, &entry_end, &entry_crc); }
    }
    if ((flags & ASSET_XSCAN_PACK_CRC) && asset_crc32_final(pack_state) != pack->crc) { deferred = ASSET_ERR_CRC; }
    if (flags & ASSET_XSCAN_PLAIN_CRC) { result->plain_crc = asset_crc32_final(plain_state); }
    if (deferred != ASSET_OK) { return deferred; }
    if (flags & ASSET_XSCAN_ENTRIES) {
        for (uint32_t i = 0; i < pack->count; ++i) {
            asset_xentry_t x;
            memset(&x, 0, sizeof(x));
            x.offset = asset_entry_decode(manifest + i * ASSET_ENTRY_SIZE, &x.entry);
            asset_error_t error = x.entry.type == ASSET_AUDIO ? xpack_check_audio(r, &x) :
                xpack_check_table(r, &x, w, window_bytes);
            if (error != ASSET_OK) { return error; }
        }
    }
    return ASSET_OK;
}

asset_error_t asset_xpack_frame(const asset_reader_t *r, const asset_xentry_t *v, uint32_t frame,
                                uint8_t *slot, size_t slot_bytes, uint32_t *used)
{
    if (r == NULL || r->read == NULL || v == NULL || slot == NULL || used == NULL ||
        v->entry.type != ASSET_VIDEO || frame >= v->entry.frames ||
        slot_bytes < ASSET_FRAME_DESC_BYTES + ASSET_BLOCK_SIZE) { return ASSET_ERR_ARGUMENT; }
    const asset_entry_t *e = &v->entry;
    int more = frame + 1U < e->frames;
    uint32_t table_end = e->frames * ASSET_FRAME_DESC_BYTES;
    if (table_end > e->size) { return ASSET_ERR_BOUNDS; }
    /* The next frame's first descriptor, when there is one, marks where this payload ends. */
    if (xpack_read(r, v->offset + frame * ASSET_FRAME_DESC_BYTES, slot,
                   ASSET_FRAME_DESC_BYTES + (more ? ASSET_BLOCK_SIZE : 0U))) { return ASSET_ERR_IO; }
    uint32_t start = asset_read_u32(slot + 8);
    uint32_t end = more ? asset_read_u32(slot + ASSET_FRAME_DESC_BYTES + 8) : e->size;
    if (start < table_end || end < start || end > e->size) { return ASSET_ERR_BOUNDS; }
    uint32_t payload = end - start;
    if (payload > ASSET_FRAME_PAYLOAD_MAX || ASSET_FRAME_DESC_BYTES + payload > slot_bytes) { return ASSET_ERR_BOUNDS; }
    uint32_t cursor = start;
    for (uint32_t b = 0; b < 8; ++b) {
        const uint8_t *d = slot + b * ASSET_BLOCK_SIZE;
        uint32_t codec = asset_read_u32(d), n = asset_read_u32(d + 4), off = asset_read_u32(d + 8);
        uint32_t raw = b == 7 ? 960U : ASSET_BAND_BYTES;
        if (off != cursor || n > end - cursor) { return ASSET_ERR_BOUNDS; }
        if (codec == ASSET_SKIP) {
            /* Frame 0 of a loop redraws everything: a SKIP there would show stale bands. */
            if (n != 0 || frame == 0) { return ASSET_ERR_BLOCK; }
        } else if (codec == ASSET_RAW) {
            if (n != raw) { return ASSET_ERR_BLOCK; }
        } else if (codec == ASSET_LZ4) {
            if (n == 0 || n >= raw) { return ASSET_ERR_BLOCK; }
        } else { return ASSET_ERR_BLOCK; }
        cursor += n;
    }
    if (cursor != end) { return ASSET_ERR_BOUNDS; }
    cursor = start;
    for (uint32_t b = 0; b < 8; ++b) {
        uint8_t *d = slot + b * ASSET_BLOCK_SIZE;
        uint32_t n = asset_read_u32(d + 4);
        asset_write_u32(d + 8, ASSET_FRAME_DESC_BYTES + (cursor - start));
        cursor += n;
    }
    if (payload && xpack_read(r, v->offset + start, slot + ASSET_FRAME_DESC_BYTES, payload)) { return ASSET_ERR_IO; }
    *used = ASSET_FRAME_DESC_BYTES + payload;
    return ASSET_OK;
}
