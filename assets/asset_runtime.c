#include "asset_runtime.h"
#include <string.h>

uint64_t asset_frame_deadline(uint32_t frames, uint32_t num, uint32_t den)
{
    return num ? ((uint64_t)frames * 1000000U * den + num - 1U) / num : 0;
}

int asset_region_fits(uint32_t address, uint32_t bytes)
{
    return address >= ASSET_PSRAM_BASE && address - ASSET_PSRAM_BASE <= ASSET_PSRAM_CAPACITY &&
        bytes <= ASSET_PSRAM_CAPACITY - (address - ASSET_PSRAM_BASE);
}

void asset_pipeline_begin(asset_pipeline_t *pipeline)
{
    pipeline->next = 0;
    pipeline->pending = 0;
}
unsigned asset_pipeline_buffer(const asset_pipeline_t *pipeline) { return pipeline->next; }
void asset_pipeline_sent(asset_pipeline_t *pipeline)
{
    pipeline->pending = 1;
    pipeline->next ^= 1U;
}

int asset_upload_begin(asset_upload_t *s, void *destination, uint32_t capacity,
                       uint32_t size, uint32_t crc)
{
    memset(s, 0, sizeof(*s));
    if (!destination || size < ASSET_HEADER_SIZE || size > capacity) { return -1; }
    s->destination = destination;
    s->size = size;
    s->crc = crc;
    return 0;
}

int asset_upload_begin_sink(asset_upload_t *s, uint32_t capacity, uint32_t size, uint32_t crc,
                            asset_upload_sink_t sink, void *context)
{
    memset(s, 0, sizeof(*s));
    if (!sink || size < ASSET_HEADER_SIZE || size > capacity) { return -1; }
    s->sink = sink;
    s->sink_context = context;
    s->size = size;
    s->crc = crc;
    return 0;
}

unsigned asset_upload_chunk(asset_upload_t *s, uint32_t sequence,
                            const void *data, uint32_t size, uint32_t crc)
{
    if (sequence != s->sequence) { return 2; }
    if ((!s->destination && !s->sink) || s->failed || !size || size > ASSET_UPLOAD_CHUNK ||
        size > s->size - s->received || asset_crc32(data, size) != crc) { return 1; }
    if (s->sink) {
        /* The medium may already hold part of this chunk after a failure, so a failed
         * sink call ends the upload instead of letting the host retry the same range. */
        if (s->sink(s->sink_context, s->received, data, size)) { s->failed = 1; return 1; }
    } else {
        memcpy(s->destination + s->received, data, size);
    }
    s->received += size;
    ++s->sequence;
    return 0;
}

asset_error_t asset_upload_finish(asset_upload_t *s, asset_pack_t *pack)
{
    memset(pack, 0, sizeof(*pack));
    if (!s->destination || s->received != s->size) { return ASSET_ERR_BOUNDS; }
    if (asset_crc32(s->destination, s->size) != s->crc) { return ASSET_ERR_CRC; }
    return asset_pack_open(pack, s->destination, s->size);
}

int asset_wire_feed(asset_wire_t *w, asset_upload_t *upload, uint8_t byte,
                    uint32_t *sequence, unsigned *status)
{
    w->bytes[w->used++] = byte;
    while (w->used) {
        if (w->bytes[0] != 'A' || (w->used > 1 && w->bytes[1] != 'P')) {
            memmove(w->bytes, w->bytes + 1, --w->used);
            continue;
        }
        if (w->used < 8) { return 0; }
        uint32_t n = (uint32_t)w->bytes[6] | ((uint32_t)w->bytes[7] << 8);
        *sequence = asset_read_u32(w->bytes + 2);
        if (!n || n > ASSET_UPLOAD_CHUNK) {
            memmove(w->bytes, w->bytes + 1, --w->used);
            *status = 1;
            return 1;
        }
        if (w->used < n + 12U) { return 0; }
        *status = asset_upload_chunk(upload, *sequence, w->bytes + 8, n,
                                    asset_read_u32(w->bytes + 8 + n));
        if (*status == 2) { *sequence = upload->sequence; }
        /* A corrupt candidate may contain the next real sync. */
        if (*status == 1) { memmove(w->bytes, w->bytes + 1, --w->used); }
        else { w->used = 0; }
        return 1;
    }
    return 0;
}
