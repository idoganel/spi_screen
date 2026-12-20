#ifndef ASSET_PACK_H
#define ASSET_PACK_H
#include <stddef.h>
#include <stdint.h>

#define ASSET_HEADER_SIZE 32U
#define ASSET_ENTRY_SIZE 80U
#define ASSET_BLOCK_SIZE 12U
#define ASSET_BAND_ROWS 34U
#define ASSET_BAND_BYTES 16320U
#define ASSET_MAX_ENTRIES 256U
#define ASSET_MAX_BYTES (256U * 1024U * 1024U)

typedef enum { ASSET_OK, ASSET_ERR_ARGUMENT, ASSET_ERR_HEADER, ASSET_ERR_BOUNDS,
               ASSET_ERR_CRC, ASSET_ERR_ENTRY, ASSET_ERR_BLOCK, ASSET_ERR_DECODE,
               ASSET_ERR_IO /* X2: the medium behind a windowed pack failed to read */ } asset_error_t;
enum { ASSET_VIDEO = 1, ASSET_ANIM = 2, ASSET_IMAGE = 3, ASSET_AUDIO = 4 };
enum { ASSET_RGB565_WIRE = 1, ASSET_RGB565 = 2, ASSET_RGB565A8 = 3 };
enum { ASSET_SKIP = 0, ASSET_LZ4 = 1, ASSET_RAW = 2 };

/* Views borrow immutable input memory; keep the pack alive and unchanged. */
typedef struct { const uint8_t *data; uint32_t size, count; } asset_pack_t;
typedef struct {
    char name[32];
    uint32_t type, width, height, frames, fps_num, fps_den, format, flags, version;
    const uint8_t *data;
    uint32_t size, blocks_per_frame, frame_bytes;
} asset_entry_t;
typedef struct { uint32_t codec, size, raw_size; const uint8_t *data; } asset_block_t;

uint32_t asset_read_u32(const uint8_t *p);
void asset_write_u32(uint8_t *p, uint32_t value);
uint32_t asset_crc32(const void *data, size_t size);
uint32_t asset_pack_crc32(const void *data, size_t size);
/* Incremental CRC32 for data that is read through a window (xflash packs):
 * state = ASSET_CRC_INIT, update per piece, asset_crc32_final(state) == asset_crc32(whole). */
#define ASSET_CRC_INIT UINT32_MAX
uint32_t asset_crc32_update(uint32_t state, const void *data, size_t size);
uint32_t asset_crc32_final(uint32_t state);
/* Decode one 80-byte manifest record. entry->data stays NULL (the caller knows
 * whether the pack is mapped or windowed); returns the record's entry-region
 * offset. asset_pack_entry() is this plus `pack->data + offset`. */
uint32_t asset_entry_decode(const uint8_t *record, asset_entry_t *entry);
/* Name and field limits of one decoded entry (everything asset_pack_open checks
 * about a record except bounds, duplicates, CRCs and block tables).
 * `version` is the pack header's format version. ASSET_OK or ASSET_ERR_ENTRY. */
asset_error_t asset_entry_check(const asset_entry_t *entry, uint32_t version);
asset_error_t asset_pack_open(asset_pack_t *pack, const void *data, size_t size);
/* Zero-initialize once, then feed successive, disjoint ranges of the same
 * immutable prefix. CRCs are stored finalized (empty string = 0). Whole
 * covers the table and completed entries. A zero count disables reuse. */
typedef struct {
    uint32_t whole, entry[ASSET_MAX_ENTRIES];
    uint32_t count, index, next, remaining;
} asset_pack_crcs_t;
void asset_pack_crc_feed(asset_pack_crcs_t *crcs, const uint8_t *data, uint32_t begin, uint32_t end);
/* Only for the freshly received bytes covered by crcs. NULL recomputes both passes. */
asset_error_t asset_pack_open_with_crcs(asset_pack_t *pack, const void *data, size_t size,
                                        const asset_pack_crcs_t *crcs);
asset_error_t asset_pack_entry(const asset_pack_t *pack, uint32_t index, asset_entry_t *entry);
asset_error_t asset_pack_find(const asset_pack_t *pack, const char *name, asset_entry_t *entry);
asset_error_t asset_entry_block(const asset_entry_t *entry, uint32_t frame, uint32_t band,
                                asset_block_t *block);
asset_error_t asset_block_decode(const asset_block_t *block, void *output, size_t capacity);
const char *asset_error_string(asset_error_t error);
#endif
