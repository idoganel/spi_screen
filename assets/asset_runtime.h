#ifndef ASSET_RUNTIME_H
#define ASSET_RUNTIME_H
#include "asset_pack.h"

/* First 4 KiB of PSRAM is rewritten by the boot chain on every reset (chip-limits
 * #13). The 64-byte retained-pack header (asset_retain.h) opens the usable region
 * and the pack bytes follow it, both 32-byte aligned. */
#define ASSET_PSRAM_HEADER 0x60001000U
#define ASSET_PSRAM_HEADER_BYTES 64U
#define ASSET_PSRAM_BASE (ASSET_PSRAM_HEADER + ASSET_PSRAM_HEADER_BYTES)
#if defined(CC35_WIFI) && CC35_WIFI
#define ASSET_PSRAM_CAPACITY (8U * 1024U * 1024U - 4096U - ASSET_PSRAM_HEADER_BYTES - 327680U)
#else
#define ASSET_PSRAM_CAPACITY (8U * 1024U * 1024U - 4096U - ASSET_PSRAM_HEADER_BYTES)
#endif
#define ASSET_UPLOAD_CHUNK 4096U

/* Deadlines are relative to a 64-bit elapsed clock, including the last hold. */
uint64_t asset_frame_deadline(uint32_t frames, uint32_t num, uint32_t den);
int asset_region_fits(uint32_t address, uint32_t bytes);
typedef struct { unsigned next; int pending; } asset_pipeline_t;
void asset_pipeline_begin(asset_pipeline_t *pipeline);
unsigned asset_pipeline_buffer(const asset_pipeline_t *pipeline);
void asset_pipeline_sent(asset_pipeline_t *pipeline);

typedef struct {
    uint8_t *destination;
    uint32_t size, received, sequence, crc;
} asset_upload_t;
int asset_upload_begin(asset_upload_t *state, void *destination, uint32_t capacity,
                       uint32_t size, uint32_t crc);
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
