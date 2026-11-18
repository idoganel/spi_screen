#ifndef ASSET_STORE_H
#define ASSET_STORE_H
#include "asset_pack.h"

/* Envelope around an opaque asset_pack, never part of the transferable pack.
 * LE words: magic, version, size, pack CRC, sequence, reserved[9], header CRC
 * (bytes 0..55), inverted magic. Program the magic last, after payload verify. */
#define ASSET_STORE_HEADER_BYTES 64U
#define ASSET_STORE_REGION_BYTES (1280U * 1024U)
#define ASSET_STORE_CAPACITY (ASSET_STORE_REGION_BYTES - ASSET_STORE_HEADER_BYTES)
#define ASSET_STORE_SECTOR 4096U
#define ASSET_STORE_MAGIC 0x46535053U
#define ASSET_STORE_REQUEST_BYTES 32U
#define ASSET_STORE_REQUEST_MAGIC 0x51535053U
typedef struct { uint32_t size, crc, sequence; } asset_store_info_t;
enum { ASSET_STORE_SAVE = 1, ASSET_STORE_ERASE = 2 };
typedef struct { unsigned operation; asset_store_info_t pack; } asset_store_request_t;
typedef enum { ASSET_SOURCE_BUILTIN, ASSET_SOURCE_STORE, ASSET_SOURCE_PSRAM } asset_source_t;
asset_source_t asset_store_source(int psram_valid, int store_valid);
void asset_store_header(void *header, const asset_store_info_t *info);
int asset_store_check(const void *header, uint32_t capacity, asset_store_info_t *info);
void asset_store_stage(void *record, const asset_store_request_t *request);
int asset_store_request(const void *record, uint32_t capacity, asset_store_request_t *request);
int asset_store_matches(const asset_store_request_t *request, const asset_store_info_t *retained);
typedef struct {
    void *context;
    int (*read)(void *, uint32_t, void *, size_t);
    int (*erase)(void *, uint32_t, size_t);
    int (*write)(void *, uint32_t, const void *, size_t);
    uint32_t (*ms)(void *);
} asset_store_io_t;
typedef struct { uint32_t erase_ms, write_ms, verify_ms; } asset_store_times_t;
/* Caller serializes IO and permits mutations only before any radio start.
 * Returns a static failure reason, or NULL on success. Invalid input never erases. */
const char *asset_store_save(const asset_store_io_t *io, const void *data,
                            const asset_store_info_t *info, asset_store_times_t *times);
const char *asset_store_load(const asset_store_io_t *io, void *data, uint32_t capacity,
                            asset_pack_t *pack, asset_store_info_t *info);
const char *asset_store_erase(const asset_store_io_t *io);
#endif
