/* X2: the external-flash pack store on a fake NOR flash: envelope, commit order,
 * invalid-on-interrupt, erase-ahead bounds, windowed validation against asset_pack_open,
 * and the UART chunk path (sequence/CRC/duplicates/sink failure). */
#include "asset_xfixture.h"
#include "asset_runtime.h"
#include "asset_xstore.h"

#define DEVICE_BYTES (2U * 1024U * 1024U)
#define PAGE 256U
static uint8_t test_flash[DEVICE_BYTES];
static int test_budget = -1, test_ops, test_fail_reads_at = -1, test_reads;
static uint32_t test_clock, test_erases4, test_erases64, test_programs;
static struct { uint32_t address, bytes; } test_erase_log[4096];
static uint32_t test_erase_count;

static int test_read(void *context, uint32_t address, void *dst, size_t bytes)
{
    (void)context;
    CHECK(address <= DEVICE_BYTES && bytes <= DEVICE_BYTES - address);
    if (test_fail_reads_at >= 0 && test_reads++ >= test_fail_reads_at) { return -1; }
    memcpy(dst, test_flash + address, bytes);
    return 0;
}
static int test_spend(void)
{
    if (test_budget >= 0 && test_ops >= test_budget) { return -1; }
    ++test_ops;
    return 0;
}
static int test_erase(void *context, uint32_t address, uint32_t bytes)
{
    (void)context;
    CHECK((bytes == 4096U || bytes == 65536U) && address % bytes == 0 && address + bytes <= DEVICE_BYTES);
    if (test_spend()) { return -1; }
    memset(test_flash + address, 255, bytes);
    /* The erase-bounds test resets the log; the interrupt sweep only needs the counters. */
    if (test_erase_count < sizeof(test_erase_log) / sizeof(test_erase_log[0])) {
        test_erase_log[test_erase_count].address = address; test_erase_log[test_erase_count].bytes = bytes;
    }
    ++test_erase_count;
    if (bytes == 4096U) { ++test_erases4; } else { ++test_erases64; }
    return 0;
}
static int test_program(void *context, uint32_t address, const void *src, size_t bytes)
{
    (void)context;
    CHECK(address <= DEVICE_BYTES && bytes <= DEVICE_BYTES - address && bytes);
    if (test_spend()) { return -1; }
    const uint8_t *p = src;
    for (size_t i = 0; i < bytes; ++i) {
        /* NOR: a program can only clear bits, so every target byte must be erased. */
        CHECK((test_flash[address + i] & p[i]) == p[i]);
        test_flash[address + i] &= p[i];
    }
    test_programs += (uint32_t)((address + bytes - 1U) / PAGE - address / PAGE + 1U);
    return 0;
}
static uint32_t test_us(void *context) { (void)context; return test_clock += 3001; }
static const asset_xstore_io_t test_io = {NULL, test_read, test_erase, test_program, test_us};

static uint8_t test_window[16320], test_scratch[ASSET_MANIFEST_MAX];
static uint32_t test_capacity(void) { return asset_xstore_capacity(DEVICE_BYTES); }
static void test_reset_device(uint8_t fill)
{
    memset(test_flash, fill, sizeof(test_flash));
    test_budget = -1; test_ops = 0; test_fail_reads_at = -1; test_reads = 0;
    test_erases4 = test_erases64 = test_programs = test_erase_count = 0;
}

/* The UART path's write loop: 4096-byte chunks, like asset_wire_feed delivers. */
static const char *test_store(asset_xstore_writer_t *w, const asset_blob_t *blob, asset_xstore_result_t *result)
{
    const char *reason = asset_xstore_begin(w, &test_io, test_capacity(), (uint32_t)blob->size, asset_crc32(blob->data, blob->size));
    for (size_t offset = 0; !reason && offset < blob->size;) {
        size_t n = blob->size - offset > ASSET_UPLOAD_CHUNK ? ASSET_UPLOAD_CHUNK : blob->size - offset;
        reason = asset_xstore_write(w, blob->data + offset, n);
        offset += n;
    }
    return reason ? reason : asset_xstore_finish(w, test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), result);
}
static asset_xstore_status_t test_open(asset_xstore_open_t *open)
{
    asset_error_t detail;
    return asset_xstore_open(&test_io, test_capacity(), test_scratch, sizeof(test_scratch), open, &detail);
}

static void test_envelope(void)
{
    uint8_t h[64], torn[64];
    asset_store_info_t info = {123456, 0xdeadbeefU, 9}, check;
    asset_xstore_header(h, &info);
    CHECK(asset_xstore_check(h, 200000, &check) == ASSET_XSTORE_OK && !memcmp(&info, &check, sizeof(info)));
    CHECK(asset_xstore_check(h, 123455, &check) == ASSET_XSTORE_BAD_SIZE);
    /* Not interchangeable with the internal P2 store: different magic. */
    asset_store_info_t p2 = {1000, 1, 1};
    asset_store_header(torn, &p2);
    CHECK(asset_xstore_check(torn, 200000, &check) == ASSET_XSTORE_BAD_MAGIC);
    for (unsigned i = 0; i < 64; ++i) {
        memcpy(torn, h, 64); torn[i] ^= 1;
        CHECK(asset_xstore_check(torn, 200000, &check) != ASSET_XSTORE_OK);
    }
    /* Flash programming clears bits only: a prefix of the header over erased flash. */
    for (unsigned n = 0; n < 64; ++n) {
        memset(torn, 255, 64); memcpy(torn, h, n);
        CHECK(asset_xstore_check(torn, 200000, &check) != ASSET_XSTORE_OK);
    }
    /* The commit programs bytes 4..63 first, so the magic word decides: every state
     * before the last program has no magic, i.e. no valid envelope. */
    memset(torn, 255, 64); memcpy(torn + 4, h + 4, 60);
    CHECK(asset_xstore_check(torn, 200000, &check) == ASSET_XSTORE_NONE);
    memcpy(torn, h, 4);
    CHECK(asset_xstore_check(torn, 200000, &check) == ASSET_XSTORE_OK);
    const uint32_t bad_sizes[] = {0, ASSET_HEADER_SIZE - 1, 200001, UINT32_MAX};
    for (unsigned i = 0; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); ++i) {
        memcpy(torn, h, 64); asset_write_u32(torn + 8, bad_sizes[i]);
        asset_write_u32(torn + 56, asset_crc32(torn, 56));
        CHECK(asset_xstore_check(torn, 200000, &check) == ASSET_XSTORE_BAD_SIZE);
    }
    memcpy(torn, h, 64); asset_write_u32(torn + 16, 0); asset_write_u32(torn + 56, asset_crc32(torn, 56));
    CHECK(asset_xstore_check(torn, 200000, &check) == ASSET_XSTORE_BAD_SIZE);   /* sequence is never 0 */
    CHECK(asset_xstore_capacity(16U * 1024U * 1024U) == 16773120U);            /* W25Q12PW */
    CHECK(asset_xstore_capacity(32U * 1024U * 1024U) == 16773120U);            /* limited=1 part */
    CHECK(asset_xstore_capacity(4U * 1024U * 1024U) == 4190208U);
    CHECK(asset_xstore_capacity(4096) == 0 && asset_xstore_capacity(0) == 0);
}

static void test_commit_and_interrupt(const asset_blob_t *old_pack, const asset_blob_t *pack)
{
    asset_xstore_writer_t w;
    asset_xstore_result_t result;
    asset_xstore_open_t open;
    test_reset_device(255);
    CHECK(!test_store(&w, old_pack, &result) && result.info.sequence == 1);
    CHECK(test_open(&open) == ASSET_XSTORE_OK && open.info.size == old_pack->size && open.pack.count == 1);
    CHECK(result.entries == 1);
    static uint8_t snapshot[DEVICE_BYTES];
    memcpy(snapshot, test_flash, sizeof(snapshot));
    /* Count the mutating operations of a complete replacement. */
    test_budget = -1; test_ops = 0;
    CHECK(!test_store(&w, pack, &result) && result.info.sequence == 2);
    int total = test_ops;
    CHECK(total > 40 && test_open(&open) == ASSET_XSTORE_OK && open.info.size == pack->size && open.info.sequence == 2);
    CHECK(result.erase_ms > 0 && result.program_ms > 0 && result.verify_ms > 0);
    printf("interrupt sweep: a %zu B upload is %d erase/program operations; failing at each one\n", pack->size, total);
    /* Fail at every single operation: the store is never valid afterwards (the one
     * exception is a failure of the very first erase, which changes nothing). */
    for (int k = 0; k < total; ++k) {
        memcpy(test_flash, snapshot, sizeof(snapshot));
        test_budget = k; test_ops = 0;
        const char *reason = test_store(&w, pack, &result);
        CHECK(reason != NULL);
        asset_xstore_status_t status = test_open(&open);
        if (k == 0) {
            CHECK(status == ASSET_XSTORE_OK && open.info.sequence == 1 && open.info.size == old_pack->size);
        } else {
            CHECK(status == (k == 1 ? ASSET_XSTORE_NONE : ASSET_XSTORE_INTERRUPTED));
        }
        /* The next full upload recovers; the sequence continues from a failed attempt's marker. */
        test_budget = -1; test_ops = 0;
        reason = test_store(&w, old_pack, &result);
        if (reason) { fprintf(stderr, "k=%d recovery reason=%s\n", k, reason); }
        CHECK(!reason && test_open(&open) == ASSET_XSTORE_OK &&
              open.info.sequence >= 1 && open.info.size == old_pack->size);
    }
    /* A bad payload never commits: flip one flash byte after programming. */
    for (uint32_t position = 0; position < pack->size; position += (uint32_t)pack->size / 37U + 1U) {
        memcpy(test_flash, snapshot, sizeof(snapshot));
        test_budget = -1;
        const char *reason = asset_xstore_begin(&w, &test_io, test_capacity(), (uint32_t)pack->size, asset_crc32(pack->data, pack->size));
        CHECK(!reason);
        for (size_t offset = 0; !reason && offset < pack->size;) {
            size_t n = pack->size - offset > 4096 ? 4096 : pack->size - offset;
            reason = asset_xstore_write(&w, pack->data + offset, n);
            offset += n;
        }
        CHECK(!reason);
        test_flash[ASSET_XSTORE_DATA + position] ^= 0x10;   /* flash fault between program and read-back */
        reason = asset_xstore_finish(&w, test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result);
        /* Header/manifest damage is rejected before the CRC pass even starts. */
        CHECK(reason && (!strcmp(reason, "readback_crc") || (position < 112 && !strcmp(reason, "pack_invalid"))));
        CHECK(test_open(&open) == ASSET_XSTORE_INTERRUPTED);
    }
    /* Reads that fail during validation are reported, never committed. */
    for (int at = 0; at < 6; ++at) {
        memcpy(test_flash, snapshot, sizeof(snapshot));
        CHECK(!asset_xstore_begin(&w, &test_io, test_capacity(), (uint32_t)pack->size, asset_crc32(pack->data, pack->size)));
        for (size_t offset = 0; offset < pack->size;) {
            size_t n = pack->size - offset > 4096 ? 4096 : pack->size - offset;
            CHECK(!asset_xstore_write(&w, pack->data + offset, n));
            offset += n;
        }
        test_fail_reads_at = at; test_reads = 0;
        const char *reason = asset_xstore_finish(&w, test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result);
        test_fail_reads_at = -1;
        CHECK(reason && !strcmp(reason, "read") && test_open(&open) == ASSET_XSTORE_INTERRUPTED);
    }
    /* Incomplete upload. */
    memcpy(test_flash, snapshot, sizeof(snapshot));
    CHECK(!asset_xstore_begin(&w, &test_io, test_capacity(), (uint32_t)pack->size, 0));
    CHECK(!asset_xstore_write(&w, pack->data, 4096));
    const char *reason = asset_xstore_finish(&w, test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result);
    CHECK(reason && !strcmp(reason, "incomplete") && test_open(&open) == ASSET_XSTORE_INTERRUPTED);
    CHECK(asset_xstore_write(&w, pack->data, pack->size)); /* more than announced */
}

static void test_erase_bounds(void)
{
    /* Sizes around every boundary the planner cares about; contents are not a valid pack. */
    static const uint32_t sizes[] = {32, 4096, 4097, 61440, 61441, 65536, 65536 + 4096 + 1, 200000, 1048576 + 1};
    static uint8_t chunk[4096];
    for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
        asset_xstore_writer_t w;
        test_reset_device(0x5a);                      /* a pattern an erase would destroy */
        CHECK(!asset_xstore_begin(&w, &test_io, test_capacity(), sizes[s], 0));
        for (uint32_t offset = 0; offset < sizes[s];) {
            uint32_t n = sizes[s] - offset > sizeof(chunk) ? (uint32_t)sizeof(chunk) : sizes[s] - offset;
            for (uint32_t i = 0; i < n; ++i) { chunk[i] = (uint8_t)(offset + i); }
            /* Erased flash for the write: the fake CHECKs it. */
            CHECK(!asset_xstore_write(&w, chunk, n));
            offset += n;
        }
        uint32_t end = ASSET_XSTORE_DATA + ((sizes[s] + 4095U) & ~4095U), covered = 0;
        CHECK(test_erase_log[0].address == 0 && test_erase_log[0].bytes == 4096);   /* invalidation first */
        for (uint32_t i = 1; i < test_erase_count; ++i) {
            CHECK(test_erase_log[i].address == ASSET_XSTORE_DATA + covered);       /* in order, no gaps */
            CHECK(test_erase_log[i].address + test_erase_log[i].bytes <= end);     /* never past the pack end */
            if (test_erase_log[i].bytes == 65536U) { CHECK(test_erase_log[i].address % 65536U == 0); }
            covered += test_erase_log[i].bytes;
        }
        CHECK(ASSET_XSTORE_DATA + covered == end);
        for (uint32_t a = end; a < DEVICE_BYTES; a += 509) { CHECK(test_flash[a] == 0x5a); }
        if (sizes[s] >= 200000) { CHECK(test_erases64 >= 2); }
        if (sizes[s] <= 61440) { CHECK(test_erases64 == 0); }
    }
    /* The largest pack the device takes. */
    asset_xstore_writer_t w;
    test_reset_device(0xa5);
    CHECK(!asset_xstore_begin(&w, &test_io, test_capacity(), test_capacity(), 0));
    CHECK(asset_xstore_begin(&w, &test_io, test_capacity(), test_capacity() + 1U, 0));
    CHECK(asset_xstore_begin(&w, &test_io, test_capacity(), 31, 0));
    CHECK(asset_xstore_begin(&w, &test_io, ASSET_XSTORE_LIMIT, 100, 0));       /* capacity above 16 MiB - 4 KiB */
}

/* Same verdict as asset_pack_open, through the window. */
static void test_validation_matches(const asset_blob_t *good, const char *label)
{
    uint8_t *bad = malloc(good->size);
    CHECK(bad);
    uint32_t manifest = 32U + 0U;                      /* first record */
    uint32_t region = asset_read_u32(good->data + manifest + 64);
    uint32_t last = 32U + (asset_read_u32(good->data + 16) - 1U) * 80U;
    struct { uint32_t offset, value; } edits[] = {
        {8, 3}, {20, 81}, {24, 33}, {manifest + 32, ASSET_ANIM}, {manifest + 36, 239}, {manifest + 40, 100},
        {manifest + 44, 0}, {manifest + 44, 18001}, {manifest + 48, 0}, {manifest + 48, 31}, {manifest + 52, 0},
        {manifest + 56, ASSET_RGB565}, {manifest + 60, 1}, {manifest + 64, 33}, {manifest + 68, 0},
        {manifest + 68, UINT32_MAX}, {manifest + 76, 0},
        {region, 7}, {region, ASSET_SKIP}, {region + 4, 1}, {region + 8, 0}, {region + 8, UINT32_MAX},
        {region + 12 * 8 + 4, 5},                      /* second frame: bogus stored size */
        {last + 36, 3}, {last + 44, 1},
    };
    for (unsigned i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i) {
        memcpy(bad, good->data, good->size);
        asset_write_u32(bad + edits[i].offset, edits[i].value);
        xfixture_sign(bad);
        asset_pack_t pack;
        asset_error_t expected = asset_pack_open(&pack, bad, good->size);
        asset_xstore_writer_t w;
        asset_xstore_result_t result;
        asset_blob_t blob = {bad, good->size, good->size};
        test_reset_device(255);
        const char *reason = test_store(&w, &blob, &result);
        asset_xstore_open_t open;
        if (expected == ASSET_OK) {
            CHECK(!reason && test_open(&open) == ASSET_XSTORE_OK);
        } else {
            /* The windowed manifest check also does the audio/video linkage up front, so a
             * pack broken in both ways reports the linkage (entry) where the mapped open,
             * which runs it last, reports the data-level error found first. */
            if (reason && !strcmp(reason, "pack_invalid") && result.detail == ASSET_ERR_ENTRY && !strcmp(label, "av")) { expected = ASSET_ERR_ENTRY; }
            if (!(reason && !strcmp(reason, "pack_invalid") && result.detail == expected)) {
                fprintf(stderr, "%s edit %u: mapped=%s windowed reason=%s detail=%s\n", label, i,
                    asset_error_string(expected), reason ? reason : "ok", asset_error_string(result.detail));
            }
            CHECK(reason && !strcmp(reason, "pack_invalid") && result.detail == expected);
            CHECK(test_open(&open) != ASSET_XSTORE_OK);
        }
    }
    /* An unsigned bit flip anywhere is a read-back/CRC failure, never a commit. */
    for (size_t position = 0; position < good->size; position += 4093) {
        memcpy(bad, good->data, good->size);
        bad[position] ^= 0x40;
        asset_blob_t blob = {bad, good->size, good->size};
        asset_xstore_writer_t w;
        asset_xstore_result_t result;
        asset_xstore_open_t open;
        test_reset_device(255);
        /* The host announces the CRC of the file it meant to send. */
        const char *reason = asset_xstore_begin(&w, &test_io, test_capacity(), (uint32_t)good->size, asset_crc32(good->data, good->size));
        for (size_t offset = 0; !reason && offset < blob.size;) {
            size_t n = blob.size - offset > 4096 ? 4096 : blob.size - offset;
            reason = asset_xstore_write(&w, blob.data + offset, n);
            offset += n;
        }
        if (!reason) { reason = asset_xstore_finish(&w, test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result); }
        CHECK(reason && (!strcmp(reason, "readback_crc") || (position < 32U + 80U * asset_read_u32(good->data + 16) && !strcmp(reason, "pack_invalid"))));
        CHECK(test_open(&open) != ASSET_XSTORE_OK);
    }
    free(bad);
}

static void test_open_checks(const asset_blob_t *pack)
{
    asset_xstore_writer_t w;
    asset_xstore_result_t result;
    asset_xstore_open_t open;
    asset_error_t detail;
    test_reset_device(255);
    CHECK(test_open(&open) == ASSET_XSTORE_NONE);
    CHECK(!test_store(&w, pack, &result));
    CHECK(test_open(&open) == ASSET_XSTORE_OK && open.pack.size == pack->size &&
          open.pack.crc == asset_read_u32(pack->data + 28) && open.info.crc == open.pack.crc);
    /* Opening reads the header, the manifest and the envelope only. */
    test_reads = 0; test_fail_reads_at = 1000000;
    CHECK(test_open(&open) == ASSET_XSTORE_OK && test_reads <= 3);
    test_fail_reads_at = -1;
    /* Payload damage is not found at open (that is ASSET VERIFY's job) ... */
    uint32_t payload = ASSET_XSTORE_DATA + pack->size - 10U;
    test_flash[payload] ^= 1;
    CHECK(test_open(&open) == ASSET_XSTORE_OK);
    /* ... but verify finds it, and finds nothing wrong with the intact pack. */
    const char *verdict = asset_xstore_verify(&test_io, test_capacity(), test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result);
    CHECK(verdict && !strcmp(verdict, "crc"));
    test_flash[payload] ^= 1;
    CHECK(!asset_xstore_verify(&test_io, test_capacity(), test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result) &&
          result.info.size == pack->size && result.entries == 1);
    /* Header and manifest damage are found at open. */
    uint8_t keep[96];
    memcpy(keep, test_flash + ASSET_XSTORE_DATA, sizeof(keep));
    test_flash[ASSET_XSTORE_DATA + 1] = 0;                                   /* magic bytes can only lose bits */
    CHECK(asset_xstore_open(&test_io, test_capacity(), test_scratch, sizeof(test_scratch), &open, &detail) == ASSET_XSTORE_PACK_HEADER && detail == ASSET_ERR_HEADER);
    memcpy(test_flash + ASSET_XSTORE_DATA, keep, sizeof(keep));
    test_flash[ASSET_XSTORE_DATA + 32 + 36] &= 0x0f;                         /* entry width 240 -> 0 */
    CHECK(asset_xstore_open(&test_io, test_capacity(), test_scratch, sizeof(test_scratch), &open, &detail) == ASSET_XSTORE_PACK_MANIFEST && detail == ASSET_ERR_ENTRY);
    memcpy(test_flash + ASSET_XSTORE_DATA, keep, sizeof(keep));
    /* The envelope CRC must agree with the pack header's own field. */
    uint8_t h[64];
    asset_store_info_t info = {(uint32_t)pack->size, asset_read_u32(pack->data + 28) ^ 1U, 5};
    asset_xstore_header(h, &info);
    memset(test_flash, 255, 4096);
    memcpy(test_flash, h, 64);
    CHECK(asset_xstore_open(&test_io, test_capacity(), test_scratch, sizeof(test_scratch), &open, &detail) == ASSET_XSTORE_PACK_HEADER && detail == ASSET_ERR_CRC);
    CHECK(!strcmp(asset_xstore_status_string(ASSET_XSTORE_INTERRUPTED), "interrupted_upload"));
}

/* The firmware receive loop: asset_wire_feed into the sink, then finish. */
typedef struct { asset_xstore_writer_t writer; int calls, fail_at; const char *reason; } test_sink_t;
static int test_sink(void *context, uint32_t offset, const void *data, uint32_t size)
{
    test_sink_t *s = context;
    CHECK(offset == s->writer.written);
    if (s->calls++ == s->fail_at) { return -1; }
    s->reason = asset_xstore_write(&s->writer, data, size);
    return s->reason != NULL;
}
static void test_wire_packet(uint8_t *out, uint32_t sequence, const uint8_t *data, uint32_t n)
{
    out[0] = 'A'; out[1] = 'P';
    asset_write_u32(out + 2, sequence);
    out[6] = (uint8_t)n; out[7] = (uint8_t)(n >> 8);
    memcpy(out + 8, data, n);
    asset_write_u32(out + 8 + n, asset_crc32(data, n));
}
static void test_uart_path(const asset_blob_t *pack)
{
    static uint8_t wire_packet[ASSET_UPLOAD_CHUNK + 12U];
    for (int mode = 0; mode < 3; ++mode) {
        test_sink_t sink = {{0}, 0, mode == 2 ? 3 : -1, NULL};
        asset_upload_t upload;
        asset_wire_t wire = {{0}, 0};
        test_reset_device(255);
        uint32_t crc = asset_crc32(pack->data, pack->size);
        CHECK(!asset_xstore_begin(&sink.writer, &test_io, test_capacity(), (uint32_t)pack->size, crc));
        CHECK(!asset_upload_begin_sink(&upload, test_capacity(), (uint32_t)pack->size, crc, test_sink, &sink));
        CHECK(asset_upload_begin_sink(&upload, 10, (uint32_t)pack->size, crc, test_sink, &sink));   /* over capacity */
        CHECK(!asset_upload_begin_sink(&upload, test_capacity(), (uint32_t)pack->size, crc, test_sink, &sink));
        uint32_t sequence = 0, naks = 0, duplicates = 0;
        for (uint32_t offset = 0; offset < pack->size && !upload.failed; offset += ASSET_UPLOAD_CHUNK, ++sequence) {
            uint32_t n = pack->size - offset > ASSET_UPLOAD_CHUNK ? ASSET_UPLOAD_CHUNK : (uint32_t)pack->size - offset;
            test_wire_packet(wire_packet, sequence, pack->data + offset, n);
            for (int attempt = 0; attempt < 14 && upload.sequence == sequence && !upload.failed; ++attempt) {
                uint8_t damaged[sizeof(wire_packet)];
                const uint8_t *bytes = wire_packet;
                if (mode == 1 && sequence == 2 && attempt == 0) { memcpy(damaged, wire_packet, n + 12U); damaged[10] ^= 4; bytes = damaged; }
                uint32_t acked = UINT32_MAX; unsigned status = 9;
                for (uint32_t i = 0; i < n + 12U; ++i) {
                    uint32_t s; unsigned st;
                    if (asset_wire_feed(&wire, &upload, bytes[i], &s, &st)) { acked = s; status = st; }
                }
                if (status == 1) { ++naks; }
                CHECK(status != 9 && (status != 0 || acked == sequence));
            }
            /* A duplicate of an accepted chunk is acknowledged but never programmed again. */
            if (mode == 0 && sequence == 1 && !upload.failed) {
                int calls = sink.calls; unsigned status = 9;
                for (uint32_t i = 0; i < n + 12U; ++i) { uint32_t s; unsigned st; if (asset_wire_feed(&wire, &upload, wire_packet[i], &s, &st)) { status = st; } }
                CHECK(status == 2 && sink.calls == calls); ++duplicates;
            }
        }
        if (mode == 2) {
            /* A medium failure is sticky: the chunk is never retried into flash. */
            CHECK(upload.failed && sink.calls == 4 && upload.received == 3U * ASSET_UPLOAD_CHUNK);
            asset_xstore_result_t result;
            asset_xstore_open_t open;
            CHECK(asset_xstore_finish(&sink.writer, test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result) != NULL);
            CHECK(test_open(&open) == ASSET_XSTORE_INTERRUPTED);
            continue;
        }
        CHECK(upload.received == upload.size && !sink.reason && naks == (mode == 1 ? 1U : 0U) && duplicates == (mode == 0 ? 1U : 0U));
        asset_xstore_result_t result;
        CHECK(!asset_xstore_finish(&sink.writer, test_window, sizeof(test_window), test_scratch, sizeof(test_scratch), &result));
        asset_xstore_open_t open;
        CHECK(test_open(&open) == ASSET_XSTORE_OK && !memcmp(test_flash + ASSET_XSTORE_DATA, pack->data, pack->size));
    }
}

int main(void)
{
    asset_blob_t video = xfixture_video("clip", 90, 15);                        /* 6 s: beyond the old 5 s cap */
    asset_blob_t other = xfixture_video("other", 20, 20);
    asset_blob_t av_video = xfixture_video("av", 45, 15);
    asset_blob_t av = xfixture_with_audio(&av_video, "av", 45, 15);
    asset_pack_t parsed;
    CHECK(asset_pack_open(&parsed, video.data, video.size) == ASSET_OK && asset_pack_open(&parsed, av.data, av.size) == ASSET_OK);
    test_envelope();
    test_open_checks(&other);
    test_commit_and_interrupt(&other, &video);
    test_erase_bounds();
    test_validation_matches(&other, "video");
    test_validation_matches(&av, "av");
    test_uart_path(&video);
    printf("xstore: envelope, commit order, interrupt sweep, erase bounds, windowed validation, UART path PASS (video %zu B, av %zu B)\n", video.size, av.size);
    free(video.data); free(other.data); free(av_video.data); free(av.data);
    return 0;
}
