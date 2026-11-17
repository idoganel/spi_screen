#include "asset_retain.h"
#include <string.h>

#define RETAIN_CRC_OFFSET 56U
#define RETAIN_INV_OFFSET 60U

static void asset_retain_store(void *header, uint32_t state, uint32_t size, uint32_t crc,
                               uint32_t sequence)
{
    uint8_t image[ASSET_RETAIN_HEADER_BYTES];
    memset(image, 0, sizeof(image));
    asset_write_u32(image, ASSET_RETAIN_MAGIC);
    asset_write_u32(image + 4, ASSET_RETAIN_VERSION);
    asset_write_u32(image + 8, state);
    asset_write_u32(image + 12, size);
    asset_write_u32(image + 16, crc);
    asset_write_u32(image + 20, sequence);
    asset_write_u32(image + RETAIN_CRC_OFFSET, asset_crc32(image, RETAIN_CRC_OFFSET));
    asset_write_u32(image + RETAIN_INV_OFFSET, ~ASSET_RETAIN_MAGIC);
    /* One copy from a local image; the CRC rejects a header torn by a reset. */
    memcpy(header, image, sizeof(image));
}

void asset_retain_clear(void *header) { memset(header, 0, ASSET_RETAIN_HEADER_BYTES); }

void asset_retain_begin(void *header, uint32_t sequence)
{
    asset_retain_store(header, ASSET_RETAIN_STATE_UPLOADING, 0, 0, sequence);
}

void asset_retain_commit(void *header, uint32_t size, uint32_t crc, uint32_t sequence)
{
    asset_retain_store(header, ASSET_RETAIN_STATE_COMMITTED, size, crc, sequence);
}

/* Identity checks shared by check() and next_sequence(); state/size come later. */
static asset_retain_status_t asset_retain_identity(const uint8_t *h)
{
    if (asset_read_u32(h) != ASSET_RETAIN_MAGIC) { return ASSET_RETAIN_NONE; }
    if (asset_read_u32(h + RETAIN_INV_OFFSET) != ~ASSET_RETAIN_MAGIC) { return ASSET_RETAIN_BAD_MAGIC; }
    if (asset_read_u32(h + RETAIN_CRC_OFFSET) != asset_crc32(h, RETAIN_CRC_OFFSET)) { return ASSET_RETAIN_BAD_CRC; }
    if (asset_read_u32(h + 4) != ASSET_RETAIN_VERSION) { return ASSET_RETAIN_BAD_VERSION; }
    return ASSET_RETAIN_OK;
}

uint32_t asset_retain_next_sequence(const void *header)
{
    const uint8_t *h = header;
    if (asset_retain_identity(h) != ASSET_RETAIN_OK) { return 1; }
    uint32_t next = asset_read_u32(h + 20) + 1U;
    return next ? next : 1U;
}

asset_retain_status_t asset_retain_check(const void *header, uint32_t capacity,
                                         asset_retain_info_t *info)
{
    const uint8_t *h = header;
    asset_retain_info_t scratch;
    if (!info) { info = &scratch; }
    memset(info, 0, sizeof(*info));
    asset_retain_status_t status = asset_retain_identity(h);
    if (status != ASSET_RETAIN_OK) { return status; }
    info->size = asset_read_u32(h + 12);
    info->crc = asset_read_u32(h + 16);
    info->sequence = asset_read_u32(h + 20);
    uint32_t state = asset_read_u32(h + 8);
    if (state == ASSET_RETAIN_STATE_UPLOADING) { return ASSET_RETAIN_INTERRUPTED; }
    if (state != ASSET_RETAIN_STATE_COMMITTED) { return ASSET_RETAIN_BAD_STATE; }
    if (info->size < ASSET_HEADER_SIZE || info->size > capacity) { return ASSET_RETAIN_BAD_SIZE; }
    return ASSET_RETAIN_OK;
}

asset_retain_status_t asset_retain_restore(const void *header, const void *bytes,
                                           uint32_t capacity, asset_pack_t *pack,
                                           asset_retain_info_t *info, asset_error_t *error)
{
    asset_retain_status_t status = asset_retain_check(header, capacity, info);
    memset(pack, 0, sizeof(*pack));
    if (error) { *error = ASSET_OK; }
    if (status != ASSET_RETAIN_OK) { return status; }
    const uint8_t *data = bytes;
    /* The pack's own CRC field must match what was committed, then the bytes are
     * re-validated end to end: PSRAM can decay and a header alone proves nothing. */
    if (asset_read_u32(data + 28) != info->crc) { return ASSET_RETAIN_PACK_CRC; }
    asset_error_t result = asset_pack_open(pack, bytes, info->size);
    if (error) { *error = result; }
    if (result != ASSET_OK) { memset(pack, 0, sizeof(*pack)); return ASSET_RETAIN_PACK_INVALID; }
    return ASSET_RETAIN_OK;
}

const char *asset_retain_status_string(asset_retain_status_t status)
{
    switch (status) {
    case ASSET_RETAIN_OK: return "ok";
    case ASSET_RETAIN_NONE: return "no_header";
    case ASSET_RETAIN_BAD_MAGIC: return "magic";
    case ASSET_RETAIN_BAD_VERSION: return "version";
    case ASSET_RETAIN_BAD_CRC: return "header_crc";
    case ASSET_RETAIN_INTERRUPTED: return "interrupted_upload";
    case ASSET_RETAIN_BAD_STATE: return "state";
    case ASSET_RETAIN_BAD_SIZE: return "size";
    case ASSET_RETAIN_PACK_CRC: return "pack_crc";
    case ASSET_RETAIN_PACK_INVALID: return "pack_invalid";
    }
    return "unknown";
}
