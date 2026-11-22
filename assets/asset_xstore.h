#ifndef ASSET_XSTORE_H
#define ASSET_XSTORE_H
#include "asset_store.h"
#include "asset_xpack.h"

/* X2: one asset pack on the external SPI NOR flash. Pure logic over an I/O table, so
 * the commit order and the failure paths run on the host with a fake flash.
 *
 * Layout (device addresses):
 *   0x0000  envelope, 64 bytes (same words as the P2 internal store, own magic "SPXF")
 *   0x0040  interrupted-upload marker, 16 bytes (magic "SPXU", sequence, size, ~magic)
 *   0x1000  pack byte 0 ... pack byte size-1
 * Capacity is device bytes - 4096, with the device limited to the 16 MiB X1 can reach.
 *
 * Upload order: erase sector 0 (the old pack is invalid from here on), program the
 * marker, erase ahead and program the payload, read the whole pack back and validate
 * it, and only then program the envelope, its magic last. Any prefix of that sequence
 * either leaves sector 0 without a valid envelope or ends with the finished one. */
#define ASSET_XSTORE_HEADER_BYTES 64U
#define ASSET_XSTORE_MARKER_OFFSET 64U
#define ASSET_XSTORE_MARKER_BYTES 16U
#define ASSET_XSTORE_DATA 4096U
#define ASSET_XSTORE_LIMIT 0x1000000U
#define ASSET_XSTORE_BLOCK 65536U
#define ASSET_XSTORE_MAGIC 0x46585053U
#define ASSET_XSTORE_MARKER_MAGIC 0x55585053U

typedef struct {
    void *context;
    int (*read)(void *context, uint32_t address, void *dst, size_t bytes);
    /* bytes is 4096 or 65536 and the address is aligned to it. */
    int (*erase)(void *context, uint32_t address, uint32_t bytes);
    int (*program)(void *context, uint32_t address, const void *src, size_t bytes);
    uint32_t (*us)(void *context);
} asset_xstore_io_t;

typedef enum {
    ASSET_XSTORE_OK,
    ASSET_XSTORE_NONE,          /* sector 0 erased: nothing uploaded */
    ASSET_XSTORE_INTERRUPTED,   /* an upload started and never committed */
    ASSET_XSTORE_BAD_MAGIC,
    ASSET_XSTORE_BAD_VERSION,
    ASSET_XSTORE_BAD_CRC,       /* envelope CRC, inverted magic or reserved words */
    ASSET_XSTORE_BAD_SIZE,
    ASSET_XSTORE_PACK_HEADER,   /* envelope and pack header disagree, or the header is bad */
    ASSET_XSTORE_PACK_MANIFEST, /* a manifest record fails the open-time checks */
    ASSET_XSTORE_READ           /* the flash could not be read */
} asset_xstore_status_t;

typedef struct {
    asset_store_info_t info;      /* pack size, the pack's own CRC, upload sequence */
    asset_xpack_t pack;
} asset_xstore_open_t;

uint32_t asset_xstore_capacity(uint32_t device_bytes);
void asset_xstore_header(void *header, const asset_store_info_t *info);
asset_xstore_status_t asset_xstore_check(const void *header, uint32_t capacity, asset_store_info_t *info);
void asset_xstore_marker(void *marker, uint32_t sequence, uint32_t size);
/* 1 when the 16 bytes are a complete interrupted-upload marker. */
int asset_xstore_marker_check(const void *marker, uint32_t *sequence, uint32_t *size);
const char *asset_xstore_status_string(asset_xstore_status_t status);
/* Pack reader over the device (pack offset -> device address ASSET_XSTORE_DATA + offset). */
asset_reader_t asset_xstore_reader(const asset_xstore_io_t *io);

/* Trusts a valid envelope plus the pack header and manifest checks; reads no payload.
 * `scratch` (>= 256 * 80 bytes) receives the manifest. `detail` (optional) receives
 * the pack error behind PACK_HEADER / PACK_MANIFEST. */
asset_xstore_status_t asset_xstore_open(const asset_xstore_io_t *io, uint32_t capacity,
                                        uint8_t *scratch, size_t scratch_bytes,
                                        asset_xstore_open_t *out, asset_error_t *detail);

typedef struct {
    const asset_xstore_io_t *io;
    uint32_t capacity, size, crc, sequence, written, erased;
    uint64_t erase_us, program_us, verify_us;
} asset_xstore_writer_t;
typedef struct {
    asset_store_info_t info;
    uint32_t entries, erase_ms, program_ms, verify_ms;
    asset_error_t detail;         /* pack error behind "pack_invalid" */
} asset_xstore_result_t;

/* Every function below returns a static failure reason, or NULL on success. A failed
 * begin has changed nothing when the reason is "size" or "read"; any later failure
 * leaves the store without a valid envelope. `crc` is the ordinary CRC32 of the whole
 * file the host announced. */
const char *asset_xstore_begin(asset_xstore_writer_t *writer, const asset_xstore_io_t *io,
                               uint32_t capacity, uint32_t size, uint32_t crc);
/* Sequential bytes only; erases ahead (4 KiB at the edges, 64 KiB blocks inside, never
 * past the pack's last sector) and programs in place. */
const char *asset_xstore_write(asset_xstore_writer_t *writer, const void *data, size_t bytes);
/* Read-back CRC, header/manifest/entry/block validation through `window`, then the
 * envelope commit. `scratch` as for asset_xstore_open(). */
const char *asset_xstore_finish(asset_xstore_writer_t *writer, void *window, size_t window_bytes,
                                uint8_t *scratch, size_t scratch_bytes, asset_xstore_result_t *result);
/* On-demand whole-pack CRC against the envelope (ASSET VERIFY). */
const char *asset_xstore_verify(const asset_xstore_io_t *io, uint32_t capacity, void *window,
                                size_t window_bytes, uint8_t *scratch, size_t scratch_bytes,
                                asset_xstore_result_t *result);
#endif
