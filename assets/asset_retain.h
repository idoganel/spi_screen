#ifndef ASSET_RETAIN_H
#define ASSET_RETAIN_H
#include "asset_pack.h"

/* Retained-pack header: 64 bytes kept in front of the PSRAM pack so a soft reset
 * can find the pack again. Pure logic over caller memory (no OS, no cache control);
 * the platform flushes the D-cache between the steps below.
 *
 * Little-endian words:
 *   0 magic "SPRT"   4 format version   8 state   12 pack bytes   16 pack CRC32
 *  20 upload sequence   24..55 reserved zero   56 CRC32 of bytes 0..55   60 ~magic
 *
 * Lifecycle: begin (state UPLOADING) -> pack bytes written -> pack validated ->
 * commit (state COMMITTED). A reset at any point before commit leaves UPLOADING or
 * the previous header, never a valid-looking header over half-written bytes. */
#define ASSET_RETAIN_HEADER_BYTES 64U
#define ASSET_RETAIN_MAGIC 0x54525053U
#define ASSET_RETAIN_VERSION 1U
enum { ASSET_RETAIN_STATE_UPLOADING = 1, ASSET_RETAIN_STATE_COMMITTED = 2 };

typedef enum {
    ASSET_RETAIN_OK,
    ASSET_RETAIN_NONE,         /* magic absent: erased, forgotten or power-cycled PSRAM */
    ASSET_RETAIN_BAD_MAGIC,    /* inverted magic mismatch */
    ASSET_RETAIN_BAD_VERSION,
    ASSET_RETAIN_BAD_CRC,      /* header CRC mismatch (torn or corrupted header) */
    ASSET_RETAIN_INTERRUPTED,  /* an upload started and never committed */
    ASSET_RETAIN_BAD_STATE,
    ASSET_RETAIN_BAD_SIZE,     /* below the pack header or above the PSRAM capacity */
    ASSET_RETAIN_PACK_CRC,     /* header CRC field disagrees with the pack's own CRC */
    ASSET_RETAIN_PACK_INVALID  /* full asset_pack_open validation of the bytes failed */
} asset_retain_status_t;

typedef struct { uint32_t size, crc, sequence; } asset_retain_info_t;

/* Forget: zero the header. The next check reports NONE. */
void asset_retain_clear(void *header);
/* Upload start: UPLOADING header; call before the first pack byte is written. */
void asset_retain_begin(void *header, uint32_t sequence);
/* Only after asset_pack_open succeeded on `size` bytes with whole-pack CRC `crc`. */
void asset_retain_commit(void *header, uint32_t size, uint32_t crc, uint32_t sequence);
/* Sequence for the next upload: previous valid sequence + 1, or 1. Never 0. */
uint32_t asset_retain_next_sequence(const void *header);
/* Structural check only. `info` is filled whenever the header CRC itself is valid. */
asset_retain_status_t asset_retain_check(const void *header, uint32_t capacity,
                                         asset_retain_info_t *info);
/* Header check, then complete pack validation (CRCs) of the retained bytes. On OK
 * `pack` views `bytes`; otherwise it is zeroed. `error` receives the pack error. */
asset_retain_status_t asset_retain_restore(const void *header, const void *bytes,
                                           uint32_t capacity, asset_pack_t *pack,
                                           asset_retain_info_t *info, asset_error_t *error);
const char *asset_retain_status_string(asset_retain_status_t status);
#endif
