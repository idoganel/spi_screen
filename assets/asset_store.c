#include "asset_store.h"
#include <string.h>

asset_source_t asset_store_source(int psram_valid, int store_valid)
{
    return psram_valid ? ASSET_SOURCE_PSRAM : store_valid ? ASSET_SOURCE_STORE : ASSET_SOURCE_BUILTIN;
}

void asset_store_header(void *header, const asset_store_info_t *info)
{
    uint8_t *h = header;
    memset(h, 0, ASSET_STORE_HEADER_BYTES);
    asset_write_u32(h, ASSET_STORE_MAGIC);
    asset_write_u32(h + 4, 1);
    asset_write_u32(h + 8, info->size);
    asset_write_u32(h + 12, info->crc);
    asset_write_u32(h + 16, info->sequence);
    asset_write_u32(h + 56, asset_crc32(h, 56));
    asset_write_u32(h + 60, ~ASSET_STORE_MAGIC);
}

int asset_store_check(const void *header, uint32_t capacity, asset_store_info_t *info)
{
    const uint8_t *h = header;
    memset(info, 0, sizeof(*info));
    if (asset_read_u32(h) != ASSET_STORE_MAGIC || asset_read_u32(h + 4) != 1 ||
        asset_read_u32(h + 60) != ~ASSET_STORE_MAGIC || asset_read_u32(h + 56) != asset_crc32(h, 56)) { return -1; }
    uint32_t size = asset_read_u32(h + 8);
    if (size < ASSET_HEADER_SIZE || size > capacity || size > ASSET_STORE_CAPACITY || !asset_read_u32(h + 16)) { return -1; }
    for (unsigned i = 20; i < 56; ++i) { if (h[i]) { return -1; } }
    *info = (asset_store_info_t){size, asset_read_u32(h + 12), asset_read_u32(h + 16)};
    return 0;
}

void asset_store_stage(void *record, const asset_store_request_t *request)
{
    uint8_t h[ASSET_STORE_REQUEST_BYTES] = {0};
    asset_write_u32(h, ASSET_STORE_REQUEST_MAGIC);
    asset_write_u32(h + 4, 1);
    asset_write_u32(h + 8, request->operation);
    asset_write_u32(h + 12, request->pack.size);
    asset_write_u32(h + 16, request->pack.crc);
    asset_write_u32(h + 20, request->pack.sequence);
    asset_write_u32(h + 24, asset_crc32(h, 24));
    asset_write_u32(h + 28, ~ASSET_STORE_REQUEST_MAGIC);
    memcpy(record, h, sizeof(h));
}

int asset_store_request(const void *record, uint32_t capacity, asset_store_request_t *request)
{
    const uint8_t *h = record;
    memset(request, 0, sizeof(*request));
    if (asset_read_u32(h) != ASSET_STORE_REQUEST_MAGIC || asset_read_u32(h + 4) != 1 ||
        asset_read_u32(h + 28) != ~ASSET_STORE_REQUEST_MAGIC || asset_read_u32(h + 24) != asset_crc32(h, 24)) { return -1; }
    unsigned operation = asset_read_u32(h + 8);
    asset_store_info_t info = {asset_read_u32(h + 12), asset_read_u32(h + 16), asset_read_u32(h + 20)};
    if (operation == ASSET_STORE_SAVE) {
        if (info.size < ASSET_HEADER_SIZE || info.size > capacity || info.size > ASSET_STORE_CAPACITY || !info.sequence) { return -1; }
    } else if (operation != ASSET_STORE_ERASE || info.size || info.crc || info.sequence) { return -1; }
    *request = (asset_store_request_t){operation, info};
    return 0;
}

int asset_store_matches(const asset_store_request_t *request, const asset_store_info_t *retained)
{
    return request->operation == ASSET_STORE_SAVE && retained &&
        request->pack.size == retained->size && request->pack.crc == retained->crc &&
        request->pack.sequence == retained->sequence;
}

const char *asset_store_erase(const asset_store_io_t *io)
{
    /* Erasing just the first sector invalidates the slot, without wearing every
     * payload sector. No later boot will trust the remaining payload bytes. */
    uint8_t header[ASSET_STORE_HEADER_BYTES];
    if (io->erase(io->context, 0, ASSET_STORE_SECTOR)) { return "erase"; }
    if (io->read(io->context, 0, header, sizeof(header))) { return "erase_readback"; }
    for (unsigned i = 0; i < sizeof(header); ++i) { if (header[i] != 255) { return "erase_verify"; } }
    return NULL;
}

const char *asset_store_save(const asset_store_io_t *io, const void *data,
                            const asset_store_info_t *info, asset_store_times_t *times)
{
    uint8_t header[ASSET_STORE_HEADER_BYTES], verify[256];
    asset_store_info_t check;
    asset_pack_t pack;
    memset(times, 0, sizeof(*times));
    asset_store_header(header, info);
    if (asset_store_check(header, ASSET_STORE_CAPACITY, &check) ||
        asset_pack_open(&pack, data, info->size) || asset_read_u32(pack.data + 28) != info->crc) { return "pack_invalid"; }
    uint32_t start = io->ms(io->context);
    uint32_t end = (info->size + ASSET_STORE_HEADER_BYTES + ASSET_STORE_SECTOR - 1) & ~(ASSET_STORE_SECTOR - 1);
    /* The header sector is always erased first, destroying the old commit before
     * any payload changes. The remainder can retain data past the new pack end. */
    for (uint32_t offset = 0; offset < end; offset += ASSET_STORE_SECTOR) {
        if (io->erase(io->context, offset, ASSET_STORE_SECTOR)) { return "erase"; }
    }
    times->erase_ms = io->ms(io->context) - start;
    start = io->ms(io->context);
    const uint8_t *bytes = data;
    for (uint32_t offset = 0; offset < info->size;) {
        uint32_t n = info->size - offset;
        /* Align subsequent calls to SDK pages: starting after a 64-byte header
         * with fixed 256-byte chunks would program every page twice. */
        uint32_t page = 256U - ((ASSET_STORE_HEADER_BYTES + offset) % 256U);
        if (n > page) { n = page; }
        if (io->write(io->context, ASSET_STORE_HEADER_BYTES + offset, bytes + offset, n)) { return "write"; }
        offset += n;
    }
    times->write_ms = io->ms(io->context) - start;
    start = io->ms(io->context);
    for (uint32_t offset = 0; offset < info->size;) {
        uint32_t n = info->size - offset;
        if (n > sizeof(verify)) { n = sizeof(verify); }
        if (io->read(io->context, ASSET_STORE_HEADER_BYTES + offset, verify, n) || memcmp(verify, bytes + offset, n)) { return "verify"; }
        offset += n;
    }
    /* Magic is the final commit, so all prefixes of a torn header are invalid. */
    if (io->write(io->context, 4, header + 4, sizeof(header) - 4) ||
        io->write(io->context, 0, header, 4) || io->read(io->context, 0, verify, sizeof(header)) ||
        memcmp(verify, header, sizeof(header))) { return "header_commit"; }
    times->verify_ms = io->ms(io->context) - start;
    return NULL;
}

const char *asset_store_load(const asset_store_io_t *io, void *data, uint32_t capacity,
                            asset_pack_t *pack, asset_store_info_t *info)
{
    uint8_t header[ASSET_STORE_HEADER_BYTES];
    memset(pack, 0, sizeof(*pack));
    memset(info, 0, sizeof(*info));
    if (io->read(io->context, 0, header, sizeof(header))) { return "read"; }
    if (asset_store_check(header, capacity, info)) { return "header"; }
    if (io->read(io->context, ASSET_STORE_HEADER_BYTES, data, info->size)) { return "read"; }
    if (asset_read_u32((uint8_t *)data + 28) != info->crc || asset_pack_open(pack, data, info->size)) {
        memset(pack, 0, sizeof(*pack)); return "pack_invalid";
    }
    return NULL;
}
