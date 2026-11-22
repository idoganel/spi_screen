#ifndef ASSET_XPACK_H
#define ASSET_XPACK_H
#include "asset_pack.h"

/* X2: asset packs that are NOT memory-mapped (the external flash cannot be read by
 * the CPU or DMA in place). Everything here reads through a caller-supplied window
 * and allocates nothing; offsets are pack-relative byte offsets. The rules are the
 * ones asset_pack_open() applies to a mapped pack, split into the cheap part that
 * runs every time the store is opened (header + manifest) and the full part that
 * runs once at upload end and on demand (whole-pack CRC, entry CRCs, block tables).
 * Only C library headers; no OS, no TI. */

/* Returns 0, or nonzero when the medium cannot deliver `bytes` at `offset`. */
typedef int (*asset_read_fn)(void *context, uint32_t offset, void *dst, size_t bytes);
typedef struct { asset_read_fn read; void *context; } asset_reader_t;

/* Header facts: total bytes, entry count, the pack's own CRC field, format version. */
typedef struct { uint32_t size, count, crc, version; } asset_xpack_t;
/* One manifest entry. entry.data is NULL: `offset` is the entry region's pack offset,
 * `crc` the manifest's CRC of that region. */
typedef struct { asset_entry_t entry; uint32_t offset, crc; } asset_xentry_t;

#define ASSET_FRAME_DESC_BYTES (8U * ASSET_BLOCK_SIZE)
/* Seven 34-row bands plus the two-row band, all stored RAW at worst. */
#define ASSET_FRAME_PAYLOAD_MAX (7U * ASSET_BAND_BYTES + 960U)
#define ASSET_FRAME_MAX_BYTES (ASSET_FRAME_DESC_BYTES + ASSET_FRAME_PAYLOAD_MAX)
#define ASSET_MANIFEST_MAX (ASSET_MAX_ENTRIES * ASSET_ENTRY_SIZE)

/* Header only (32 bytes): magic, version, record sizes, count, `size` equals the
 * pack's own size field. `size` comes from a trusted envelope. */
asset_error_t asset_xpack_header(const asset_reader_t *reader, uint32_t size, asset_xpack_t *pack);
/* Reads the whole manifest into `scratch` (count * 80 bytes) and checks every record:
 * canonical region offsets, names, duplicates, field limits, audio/video linkage.
 * Reads no payload and checks no CRC. */
asset_error_t asset_xpack_manifest(const asset_reader_t *reader, const asset_xpack_t *pack,
                                   uint8_t *scratch, size_t scratch_bytes);
/* One manifest record by index or name (re-reads 80 bytes; no scratch needed). */
asset_error_t asset_xpack_entry(const asset_reader_t *reader, const asset_xpack_t *pack,
                                uint32_t index, asset_xentry_t *entry);
asset_error_t asset_xpack_find(const asset_reader_t *reader, const asset_xpack_t *pack,
                               const char *name, asset_xentry_t *entry);

enum {
    ASSET_XSCAN_PACK_CRC = 1,   /* pack CRC (its own field zeroed) equals the header's */
    ASSET_XSCAN_PLAIN_CRC = 2,  /* ordinary CRC32 of every byte, returned in plain_crc */
    ASSET_XSCAN_ENTRIES = 4     /* every entry's CRC, then every block table */
};
typedef struct { uint32_t plain_crc; } asset_xscan_t;
/* One sequential pass over the pack through `window` (>= 1024 bytes, direct DMA memory
 * on the target), feeding every requested checksum from the same reads. `manifest` is
 * the scratch filled by asset_xpack_manifest(). Block tables follow the pass. */
asset_error_t asset_xpack_scan(const asset_reader_t *reader, const asset_xpack_t *pack,
                               const uint8_t *manifest, void *window, size_t window_bytes,
                               unsigned flags, asset_xscan_t *result);

/* Streaming playback: fetch VIDEO frame `frame` into `slot` as one self-contained
 * block: 8 descriptors (96 B) followed by that frame's contiguous payload, descriptor
 * offsets rewritten relative to the slot. The slot then decodes with the ordinary
 * asset_entry_block()/asset_video path as a one-frame entry. The frame is validated
 * (codecs, sizes, SKIP only after frame 0, contiguity) because the open-time checks
 * do not cover descriptor tables. `used` receives 96 + payload bytes. */
asset_error_t asset_xpack_frame(const asset_reader_t *reader, const asset_xentry_t *video,
                                uint32_t frame, uint8_t *slot, size_t slot_bytes,
                                uint32_t *used);
#endif
