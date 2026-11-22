#ifndef ASSET_STREAM_H
#define ASSET_STREAM_H
#include "asset_runtime.h"
#include "asset_xpack.h"

/* X2: frame-slot ring for streaming playback of a VIDEO that lives on the external
 * flash. A producer fetches frame N+k from the flash into a free slot while the
 * consumer decodes frame N out of an earlier slot with the ordinary band decoder.
 *
 * This is the part that can be tested on the host: slot bookkeeping, strict frame
 * order, wrap-around across loops, error stickiness. Waiting and tasks belong to the
 * platform: it blocks the producer while the ring is full and the consumer while it
 * is empty, and uses the counters below only for the decisions. One producer and one
 * consumer; the counters have a single writer each. No allocation, no OS. */

#if defined(_MSC_VER)
#include <intrin.h>
#define ASSET_STREAM_BARRIER() _ReadWriteBarrier()
#else
#define ASSET_STREAM_BARRIER() __asm__ __volatile__("" ::: "memory")
#endif

typedef struct {
    asset_reader_t reader;
    asset_xentry_t video;
    uint8_t *ring;                 /* ASSET_STREAM_SLOTS * ASSET_STREAM_SLOT_BYTES, caller memory */
    uint32_t total;                /* frames to fetch in all: entry frames * loops */
    uint32_t fetched;              /* producer only: frames fetched so far */
    volatile uint32_t produced;    /* producer only writes: frames published */
    volatile uint32_t consumed;    /* consumer only writes: frames released */
    uint32_t used[ASSET_STREAM_SLOTS];
    uint32_t bytes_read, reads;    /* producer only: flash bytes and read calls (2 per frame) */
    volatile asset_error_t error;  /* sticky: set by the producer, never cleared */
} asset_stream_t;

/* `video` is the VIDEO entry, `loops` >= 1. The ring wraps seamlessly: frame 0 of the
 * next loop is fetched right behind the last frame of this one. */
asset_error_t asset_stream_begin(asset_stream_t *stream, const asset_reader_t *reader,
                                 const asset_xentry_t *video, uint32_t loops, void *ring);
/* Producer side. */
uint32_t asset_stream_free_slots(const asset_stream_t *stream);
int asset_stream_more(const asset_stream_t *stream);          /* frames left to fetch */
/* Fetches the next frame into the next free slot and publishes it. ASSET_ERR_ARGUMENT
 * when the ring is full or everything was fetched; any other error is sticky in
 * stream->error and nothing is published. */
asset_error_t asset_stream_produce(asset_stream_t *stream);
/* Consumer side. */
uint32_t asset_stream_ready(const asset_stream_t *stream);    /* published, not yet released */
/* The oldest published frame as a one-frame VIDEO entry for asset_video_begin(); its
 * data points into the ring. ASSET_ERR_ARGUMENT when none is ready. */
asset_error_t asset_stream_peek(const asset_stream_t *stream, asset_entry_t *view);
/* Done with the frame peeked: its slot becomes free for the producer. */
void asset_stream_release(asset_stream_t *stream);
#endif
