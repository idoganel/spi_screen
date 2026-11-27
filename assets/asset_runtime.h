#ifndef ASSET_RUNTIME_H
#define ASSET_RUNTIME_H
#include "asset_pack.h"

/* First 4 KiB of PSRAM is rewritten by the boot chain on every reset (chip-limits
 * #13). The 64-byte retained-pack header (asset_retain.h) opens the usable region
 * and the pack bytes follow it, both 32-byte aligned. */
#define ASSET_PSRAM_HEADER 0x60001000U
#define ASSET_PSRAM_HEADER_BYTES 64U
#define ASSET_PSRAM_BASE (ASSET_PSRAM_HEADER + ASSET_PSRAM_HEADER_BYTES)
/* X2: xflash streaming playback keeps a frame-slot ring in PSRAM, carved
 * permanently from the top of the pack region (`.asset_ring`, linker script). A frame is
 * at most 8 descriptors (96 B) + 115,200 payload B, so a 128 KiB slot always holds one
 * whole frame. The ring exists only in CC35_XFLASH=1 builds. */
#define ASSET_STREAM_SLOTS 8U
#define ASSET_STREAM_SLOT_BYTES (128U * 1024U)
#define ASSET_STREAM_RING_BYTES (ASSET_STREAM_SLOTS * ASSET_STREAM_SLOT_BYTES)
#if defined(CC35_XFLASH) && CC35_XFLASH
#define ASSET_PSRAM_RING_RESERVE ASSET_STREAM_RING_BYTES
#else
#define ASSET_PSRAM_RING_RESERVE 0U
#endif
/* Keep the CPU-only histogram in PSRAM to preserve internal RAM headroom.
 * Its 1072 bytes on CC35xx round up to the next 32-byte section boundary. */
#define ASSET_PSRAM_GAPS_RESERVE 1088U
#if defined(CC35_BENCH_TRACE) && CC35_BENCH_TRACE
#define ASSET_PSRAM_TRACE_RESERVE (512U * 1024U)
#else
#define ASSET_PSRAM_TRACE_RESERVE 0U
#endif
#define ASSET_PSRAM_BENCH_RESERVE (ASSET_PSRAM_GAPS_RESERVE + ASSET_PSRAM_TRACE_RESERVE)
#if defined(CC35_WIFI) && CC35_WIFI
#define ASSET_PSRAM_HEAP_RESERVE 327680U
#else
#define ASSET_PSRAM_HEAP_RESERVE 0U
#endif
#define ASSET_PSRAM_CAPACITY (8U * 1024U * 1024U - 4096U - ASSET_PSRAM_HEADER_BYTES - \
                             ASSET_PSRAM_HEAP_RESERVE - ASSET_PSRAM_RING_RESERVE - ASSET_PSRAM_BENCH_RESERVE)
#define ASSET_UPLOAD_CHUNK 4096U

/* Deadlines are relative to a 64-bit elapsed clock, including the last hold. */
uint64_t asset_frame_deadline(uint32_t frames, uint32_t num, uint32_t den);
/* A held frame has no SPI completion to timestamp. */
static inline int asset_frame_presented(uint32_t sent, uint64_t elapsed, uint64_t deadline)
{
    return sent || elapsed >= deadline;
}
int asset_region_fits(uint32_t address, uint32_t bytes);
typedef struct { unsigned next; int pending; } asset_pipeline_t;
void asset_pipeline_begin(asset_pipeline_t *pipeline);
unsigned asset_pipeline_buffer(const asset_pipeline_t *pipeline);
void asset_pipeline_sent(asset_pipeline_t *pipeline);

/* Where accepted chunk bytes go: a memory destination (PSRAM pack), or a sink
 * callback (X2 programs them straight into the external flash). A sink returns 0, or
 * nonzero when the medium failed; that failure is sticky (`failed`) because a retried
 * chunk must never be programmed twice. Chunks are accepted strictly in order. */
typedef int (*asset_upload_sink_t)(void *context, uint32_t offset, const void *data, uint32_t size);
typedef struct {
    uint8_t *destination;
    uint32_t size, received, sequence, crc;
    asset_upload_sink_t sink;
    void *sink_context;
    int failed;
} asset_upload_t;
int asset_upload_begin(asset_upload_t *state, void *destination, uint32_t capacity,
                       uint32_t size, uint32_t crc);
int asset_upload_begin_sink(asset_upload_t *state, uint32_t capacity, uint32_t size, uint32_t crc,
                            asset_upload_sink_t sink, void *context);
/* 0 accepted, 1 CRC/length failure, 2 sequence failure; duplicates never write. */
unsigned asset_upload_chunk(asset_upload_t *state, uint32_t sequence,
                            const void *data, uint32_t size, uint32_t crc);
asset_error_t asset_upload_finish(asset_upload_t *state, asset_pack_t *pack);
typedef struct {
    uint8_t bytes[ASSET_UPLOAD_CHUNK + 12U];
    uint32_t used;
} asset_wire_t;
/* Byte-stream resynchronizer. Returns 1 for an ACK/NAK, with sequence/status. */
int asset_wire_feed(asset_wire_t *wire, asset_upload_t *upload, uint8_t byte,
                    uint32_t *sequence, unsigned *status);
#endif
