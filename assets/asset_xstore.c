#include "asset_xstore.h"
#include <string.h>

uint32_t asset_xstore_capacity(uint32_t device_bytes)
{
    /* X1 addresses three bytes: a bigger part is limited to its first 16 MiB. */
    uint32_t usable = device_bytes < ASSET_XSTORE_LIMIT ? device_bytes : ASSET_XSTORE_LIMIT;
    return usable > ASSET_XSTORE_DATA ? usable - ASSET_XSTORE_DATA : 0U;
}

void asset_xstore_header(void *header, const asset_store_info_t *info)
{
    uint8_t *h = header;
    memset(h, 0, ASSET_XSTORE_HEADER_BYTES);
    asset_write_u32(h, ASSET_XSTORE_MAGIC);
    asset_write_u32(h + 4, 1);
    asset_write_u32(h + 8, info->size);
    asset_write_u32(h + 12, info->crc);
    asset_write_u32(h + 16, info->sequence);
    asset_write_u32(h + 56, asset_crc32(h, 56));
    asset_write_u32(h + 60, ~ASSET_XSTORE_MAGIC);
}

asset_xstore_status_t asset_xstore_check(const void *header, uint32_t capacity, asset_store_info_t *info)
{
    const uint8_t *h = header;
    asset_store_info_t none = {0, 0, 0};
    if (info == NULL) { info = &none; }
    *info = none;
    uint32_t magic = asset_read_u32(h);
    if (magic == UINT32_MAX) { return ASSET_XSTORE_NONE; }
    if (magic != ASSET_XSTORE_MAGIC) { return ASSET_XSTORE_BAD_MAGIC; }
    if (asset_read_u32(h + 4) != 1) { return ASSET_XSTORE_BAD_VERSION; }
    if (asset_read_u32(h + 60) != ~ASSET_XSTORE_MAGIC || asset_read_u32(h + 56) != asset_crc32(h, 56)) {
        return ASSET_XSTORE_BAD_CRC;
    }
    for (unsigned i = 20; i < 56; ++i) { if (h[i]) { return ASSET_XSTORE_BAD_CRC; } }
    uint32_t size = asset_read_u32(h + 8), sequence = asset_read_u32(h + 16);
    if (size < ASSET_HEADER_SIZE || size > capacity || size > ASSET_MAX_BYTES || !sequence) { return ASSET_XSTORE_BAD_SIZE; }
    *info = (asset_store_info_t){size, asset_read_u32(h + 12), sequence};
    return ASSET_XSTORE_OK;
}

void asset_xstore_marker(void *marker, uint32_t sequence, uint32_t size)
{
    uint8_t *m = marker;
    asset_write_u32(m, ASSET_XSTORE_MARKER_MAGIC);
    asset_write_u32(m + 4, sequence);
    asset_write_u32(m + 8, size);
    asset_write_u32(m + 12, ~ASSET_XSTORE_MARKER_MAGIC);
}

int asset_xstore_marker_check(const void *marker, uint32_t *sequence, uint32_t *size)
{
    const uint8_t *m = marker;
    if (asset_read_u32(m) != ASSET_XSTORE_MARKER_MAGIC || asset_read_u32(m + 12) != ~ASSET_XSTORE_MARKER_MAGIC) { return 0; }
    if (sequence) { *sequence = asset_read_u32(m + 4); }
    if (size) { *size = asset_read_u32(m + 8); }
    return 1;
}

const char *asset_xstore_status_string(asset_xstore_status_t status)
{
    static const char *const names[] = {"ok", "none", "interrupted_upload", "magic", "version",
        "header_crc", "size", "pack_header", "pack_manifest", "read"};
    return (unsigned)status < sizeof(names) / sizeof(names[0]) ? names[status] : "unknown";
}

static int xstore_read(void *context, uint32_t offset, void *dst, size_t bytes)
{
    const asset_xstore_io_t *io = context;
    return io->read(io->context, ASSET_XSTORE_DATA + offset, dst, bytes);
}

asset_reader_t asset_xstore_reader(const asset_xstore_io_t *io)
{
    asset_reader_t reader = {xstore_read, (void *)io};
    return reader;
}

asset_xstore_status_t asset_xstore_open(const asset_xstore_io_t *io, uint32_t capacity,
                                        uint8_t *scratch, size_t scratch_bytes,
                                        asset_xstore_open_t *out, asset_error_t *detail)
{
    uint8_t h[ASSET_XSTORE_MARKER_OFFSET + ASSET_XSTORE_MARKER_BYTES];
    asset_error_t unused;
    if (detail == NULL) { detail = &unused; }
    *detail = ASSET_OK;
    memset(out, 0, sizeof(*out));
    if (io->read(io->context, 0, h, sizeof(h))) { return ASSET_XSTORE_READ; }
    asset_xstore_status_t status = asset_xstore_check(h, capacity, &out->info);
    if (status == ASSET_XSTORE_NONE && asset_xstore_marker_check(h + ASSET_XSTORE_MARKER_OFFSET, NULL, NULL)) {
        status = ASSET_XSTORE_INTERRUPTED;
    }
    if (status != ASSET_XSTORE_OK) { return status; }
    asset_reader_t reader = asset_xstore_reader(io);
    asset_error_t error = asset_xpack_header(&reader, out->info.size, &out->pack);
    if (error == ASSET_ERR_IO) { return ASSET_XSTORE_READ; }
    if (error == ASSET_OK && out->pack.crc != out->info.crc) { error = ASSET_ERR_CRC; }
    if (error != ASSET_OK) { *detail = error; return ASSET_XSTORE_PACK_HEADER; }
    error = asset_xpack_manifest(&reader, &out->pack, scratch, scratch_bytes);
    if (error == ASSET_ERR_IO) { return ASSET_XSTORE_READ; }
    if (error != ASSET_OK) { *detail = error; return ASSET_XSTORE_PACK_MANIFEST; }
    return ASSET_XSTORE_OK;
}

static uint32_t xstore_us(const asset_xstore_io_t *io) { return io->us(io->context); }

const char *asset_xstore_begin(asset_xstore_writer_t *w, const asset_xstore_io_t *io,
                               uint32_t capacity, uint32_t size, uint32_t crc)
{
    uint8_t h[ASSET_XSTORE_MARKER_OFFSET + ASSET_XSTORE_MARKER_BYTES], check[sizeof(h)], marker[ASSET_XSTORE_MARKER_BYTES];
    memset(w, 0, sizeof(*w));
    if (io == NULL || size < ASSET_HEADER_SIZE || size > capacity ||
        capacity > ASSET_XSTORE_LIMIT - ASSET_XSTORE_DATA) { return "size"; }
    if (io->read(io->context, 0, h, sizeof(h))) { return "read"; }
    /* Sequence continues from the old envelope, or from the marker of a failed upload. */
    asset_store_info_t old;
    uint32_t previous = 0;
    if (asset_xstore_check(h, UINT32_MAX, &old) == ASSET_XSTORE_OK) { previous = old.sequence; }
    else { (void)asset_xstore_marker_check(h + ASSET_XSTORE_MARKER_OFFSET, &previous, NULL); }
    w->io = io;
    w->capacity = capacity;
    w->size = size;
    w->crc = crc;
    w->sequence = previous + 1U ? previous + 1U : 1U;
    /* From here the old pack is gone: the envelope sector is erased before any payload. */
    uint32_t start = xstore_us(io);
    if (io->erase(io->context, 0, ASSET_XSTORE_DATA)) { w->io = NULL; return "erase"; }
    w->erase_us += (uint32_t)(xstore_us(io) - start);
    if (io->read(io->context, 0, check, sizeof(check))) { w->io = NULL; return "read"; }
    for (unsigned i = 0; i < sizeof(check); ++i) { if (check[i] != 255) { w->io = NULL; return "erase_verify"; } }
    /* The marker makes an interrupted upload distinguishable from a blank flash. */
    asset_xstore_marker(marker, w->sequence, size);
    start = xstore_us(io);
    if (io->program(io->context, ASSET_XSTORE_MARKER_OFFSET, marker, sizeof(marker))) { w->io = NULL; return "marker"; }
    w->program_us += (uint32_t)(xstore_us(io) - start);
    return NULL;
}

const char *asset_xstore_write(asset_xstore_writer_t *w, const void *data, size_t bytes)
{
    const asset_xstore_io_t *io = w->io;
    if (io == NULL || bytes == 0 || bytes > w->size - w->written) { return "overflow"; }
    /* The erase range ends at the pack's last sector, never beyond. */
    uint32_t end = ASSET_XSTORE_DATA + ((w->size + 4095U) & ~4095U);
    while (w->erased < w->written + bytes) {
        uint32_t address = ASSET_XSTORE_DATA + w->erased;
        uint32_t block = !(address & (ASSET_XSTORE_BLOCK - 1U)) && end - address >= ASSET_XSTORE_BLOCK ?
            ASSET_XSTORE_BLOCK : 4096U;
        uint32_t start = xstore_us(io);
        if (io->erase(io->context, address, block)) { w->io = NULL; return "erase"; }
        w->erase_us += (uint32_t)(xstore_us(io) - start);
        w->erased += block;
    }
    uint32_t start = xstore_us(io);
    if (io->program(io->context, ASSET_XSTORE_DATA + w->written, data, bytes)) { w->io = NULL; return "program"; }
    w->program_us += (uint32_t)(xstore_us(io) - start);
    w->written += (uint32_t)bytes;
    return NULL;
}

static void xstore_times(const asset_xstore_writer_t *w, asset_xstore_result_t *r)
{
    r->erase_ms = (uint32_t)(w->erase_us / 1000U);
    r->program_ms = (uint32_t)(w->program_us / 1000U);
    r->verify_ms = (uint32_t)(w->verify_us / 1000U);
}

const char *asset_xstore_finish(asset_xstore_writer_t *w, void *window, size_t window_bytes,
                                uint8_t *scratch, size_t scratch_bytes, asset_xstore_result_t *result)
{
    memset(result, 0, sizeof(*result));
    const asset_xstore_io_t *io = w->io;
    if (io == NULL) { return "aborted"; }
    if (w->written != w->size) { return "incomplete"; }
    uint32_t start = xstore_us(io);
    asset_reader_t reader = asset_xstore_reader(io);
    asset_xpack_t pack;
    asset_error_t error = asset_xpack_header(&reader, w->size, &pack);
    if (error == ASSET_OK) { error = asset_xpack_manifest(&reader, &pack, scratch, scratch_bytes); }
    if (error == ASSET_ERR_IO) { return "read"; }
    if (error != ASSET_OK) { result->detail = error; return "pack_invalid"; }
    asset_xscan_t scan;
    error = asset_xpack_scan(&reader, &pack, scratch, window, window_bytes,
                             ASSET_XSCAN_PACK_CRC | ASSET_XSCAN_PLAIN_CRC | ASSET_XSCAN_ENTRIES, &scan);
    if (error == ASSET_ERR_IO) { return "read"; }
    if (error == ASSET_ERR_ARGUMENT) { result->detail = error; return "pack_invalid"; }
    /* The announced CRC covers the file as sent: a mismatch is a transfer or flash
     * fault, whatever else the damaged bytes also break. */
    if (scan.plain_crc != w->crc) { return "readback_crc"; }
    if (error != ASSET_OK) { result->detail = error; return "pack_invalid"; }
    asset_store_info_t info = {w->size, pack.crc, w->sequence};
    uint8_t header[ASSET_XSTORE_HEADER_BYTES], verify[ASSET_XSTORE_HEADER_BYTES];
    asset_xstore_header(header, &info);
    /* Magic last: bytes 4..63 first, so no prefix of this write is a valid envelope. */
    if (io->program(io->context, 4, header + 4, sizeof(header) - 4) ||
        io->program(io->context, 0, header, 4) ||
        io->read(io->context, 0, verify, sizeof(verify)) || memcmp(verify, header, sizeof(header))) { return "commit"; }
    w->verify_us += (uint32_t)(xstore_us(io) - start);
    result->info = info;
    result->entries = pack.count;
    xstore_times(w, result);
    return NULL;
}

const char *asset_xstore_verify(const asset_xstore_io_t *io, uint32_t capacity, void *window,
                                size_t window_bytes, uint8_t *scratch, size_t scratch_bytes,
                                asset_xstore_result_t *result)
{
    asset_xstore_open_t open;
    asset_error_t detail;
    memset(result, 0, sizeof(*result));
    uint32_t start = xstore_us(io);
    asset_xstore_status_t status = asset_xstore_open(io, capacity, scratch, scratch_bytes, &open, &detail);
    if (status != ASSET_XSTORE_OK) { result->detail = detail; return asset_xstore_status_string(status); }
    asset_reader_t reader = asset_xstore_reader(io);
    asset_xscan_t scan;
    asset_error_t error = asset_xpack_scan(&reader, &open.pack, scratch, window, window_bytes, ASSET_XSCAN_PACK_CRC, &scan);
    if (error == ASSET_ERR_IO) { return "read"; }
    if (error == ASSET_ERR_CRC) { return "crc"; }
    if (error != ASSET_OK) { result->detail = error; return "pack_invalid"; }
    result->info = open.info;
    result->entries = open.pack.count;
    result->verify_ms = (uint32_t)((uint32_t)(xstore_us(io) - start) / 1000U);
    return NULL;
}
