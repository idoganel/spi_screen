#include "asset_stream.h"
#include <string.h>

asset_error_t asset_stream_begin(asset_stream_t *s, const asset_reader_t *reader,
                                 const asset_xentry_t *video, uint32_t loops, void *ring)
{
    if (s == NULL || reader == NULL || video == NULL || ring == NULL || loops == 0 ||
        video->entry.type != ASSET_VIDEO || video->entry.frames == 0 ||
        (uint64_t)video->entry.frames * loops > UINT32_MAX) { return ASSET_ERR_ARGUMENT; }
    /* Member by member: the counters are volatile, so no whole-struct memset. */
    s->reader = *reader;
    s->video = *video;
    s->ring = ring;
    s->total = video->entry.frames * loops;
    s->fetched = 0;
    s->produced = 0;
    s->consumed = 0;
    memset(s->used, 0, sizeof(s->used));
    s->bytes_read = 0;
    s->reads = 0;
    s->error = ASSET_OK;
    return ASSET_OK;
}

uint32_t asset_stream_free_slots(const asset_stream_t *s)
{
    return ASSET_STREAM_SLOTS - (s->produced - s->consumed);
}

int asset_stream_more(const asset_stream_t *s) { return s->fetched < s->total; }

asset_error_t asset_stream_produce(asset_stream_t *s)
{
    if (s->error != ASSET_OK) { return s->error; }
    if (s->fetched >= s->total || asset_stream_free_slots(s) == 0) { return ASSET_ERR_ARGUMENT; }
    uint32_t index = s->produced % ASSET_STREAM_SLOTS;
    uint32_t frames = s->video.entry.frames, frame = s->fetched % frames, used = 0;
    uint8_t *slot = s->ring + (size_t)index * ASSET_STREAM_SLOT_BYTES;
    asset_error_t error = asset_xpack_frame(&s->reader, &s->video, frame, slot, ASSET_STREAM_SLOT_BYTES, &used);
    if (error != ASSET_OK) {
        s->error = error;
        return error;
    }
    /* Descriptor bytes read: the 8 of this frame plus the next frame's first one. */
    uint32_t payload = used - ASSET_FRAME_DESC_BYTES;
    s->bytes_read += ASSET_FRAME_DESC_BYTES + (frame + 1U < frames ? ASSET_BLOCK_SIZE : 0U) + payload;
    s->reads += payload ? 2U : 1U;
    s->used[index] = used;
    ++s->fetched;
    /* The slot must be complete before the consumer can see it. */
    ASSET_STREAM_BARRIER();
    s->produced = s->produced + 1U;
    return ASSET_OK;
}

uint32_t asset_stream_ready(const asset_stream_t *s) { return s->produced - s->consumed; }

asset_error_t asset_stream_peek(const asset_stream_t *s, asset_entry_t *view)
{
    if (view == NULL || asset_stream_ready(s) == 0) { return ASSET_ERR_ARGUMENT; }
    uint32_t index = s->consumed % ASSET_STREAM_SLOTS;
    const asset_entry_t *e = &s->video.entry;
    memset(view, 0, sizeof(*view));
    memcpy(view->name, e->name, sizeof(view->name));
    view->type = ASSET_VIDEO;
    view->width = e->width;
    view->height = e->height;
    view->frames = 1;
    view->fps_num = e->fps_num;
    view->fps_den = e->fps_den;
    view->format = e->format;
    view->version = e->version;
    view->data = s->ring + (size_t)index * ASSET_STREAM_SLOT_BYTES;
    view->size = s->used[index];
    view->blocks_per_frame = 8U;
    view->frame_bytes = e->frame_bytes;
    return ASSET_OK;
}

void asset_stream_release(asset_stream_t *s)
{
    if (asset_stream_ready(s) == 0) { return; }
    /* Decoding must be finished before the producer may overwrite the slot. */
    ASSET_STREAM_BARRIER();
    s->consumed = s->consumed + 1U;
}
