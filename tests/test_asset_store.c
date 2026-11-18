#include "asset_store.h"
#include "asset_encode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint8_t test_flash[ASSET_STORE_REGION_BYTES], test_ram[ASSET_STORE_CAPACITY];
static int test_budget, test_calls, test_corrupt_read;
static uint32_t test_clock;
static int test_step(uint32_t offset, size_t size)
{
    CHECK(offset <= sizeof(test_flash) && size <= sizeof(test_flash) - offset);
    return test_budget < 0 || test_calls++ < test_budget;
}
static int test_read(void *context, uint32_t offset, void *data, size_t size)
{
    (void)context;
    if (!test_step(offset, size)) { return -1; }
    memcpy(data, test_flash + offset, size);
    if (test_corrupt_read && offset == ASSET_STORE_HEADER_BYTES) { ((uint8_t *)data)[0] ^= 1; }
    return 0;
}
static int test_erase(void *context, uint32_t offset, size_t size)
{
    (void)context;
    CHECK(offset % ASSET_STORE_SECTOR == 0 && size == ASSET_STORE_SECTOR);
    if (!test_step(offset, size)) { return -1; }
    memset(test_flash + offset, 255, size); return 0;
}
static int test_write(void *context, uint32_t offset, const void *data, size_t size)
{
    (void)context;
    CHECK(offset / 256U == (offset + size - 1U) / 256U);
    if (!test_step(offset, size)) { return -1; }
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; ++i) { CHECK((test_flash[offset + i] & bytes[i]) == bytes[i]); test_flash[offset + i] &= bytes[i]; }
    return 0;
}
static uint32_t test_ms(void *context) { (void)context; return test_clock++; }
static asset_store_io_t test_io = {NULL, test_read, test_erase, test_write, test_ms};
static void test_header_resign(uint8_t *h) { asset_write_u32(h + 56, asset_crc32(h, 56)); }
static void test_request_resign(uint8_t *h) { asset_write_u32(h + 24, asset_crc32(h, 24)); }

int main(void)
{
    uint8_t rgb[16U * 16U * 3U];
    uint32_t random = 0x12345678U;
    for (unsigned i = 0; i < sizeof(rgb); ++i) {
        random ^= random << 13; random ^= random >> 17; random ^= random << 5;
        rgb[i] = (uint8_t)random;
    }
    asset_encoder_t encoder;
    asset_blob_t blob = {0};
    CHECK(asset_encode_begin(&encoder, "fixture", ASSET_IMAGE, 16, 16, 30, 0, 0, 0, 1));
    CHECK(asset_encode_frame(&encoder, rgb));
    CHECK(asset_encode_finish(&encoder, NULL, &blob));
    asset_store_info_t info = {(uint32_t)blob.size, asset_read_u32(blob.data + 28), 7}, check;
    uint8_t header[ASSET_STORE_HEADER_BYTES], torn[ASSET_STORE_HEADER_BYTES];
    asset_store_header(header, &info);
    CHECK(!asset_store_check(header, ASSET_STORE_CAPACITY, &check) && !memcmp(&info, &check, sizeof(info)));
    CHECK(asset_store_check(header, info.size - 1, &check));
    for (unsigned i = 0; i < sizeof(header); ++i) {
        memcpy(torn, header, sizeof(torn)); torn[i] ^= 1;
        CHECK(asset_store_check(torn, ASSET_STORE_CAPACITY, &check));
    }
    for (unsigned n = 0; n < sizeof(header); ++n) {
        memset(torn, 255, sizeof(torn)); memcpy(torn, header, n);
        CHECK(asset_store_check(torn, ASSET_STORE_CAPACITY, &check));
    }
    for (unsigned n = 0; n < 4; ++n) {
        memcpy(torn, header, sizeof(torn)); memset(torn, 255, 4); memcpy(torn, header, n);
        CHECK(asset_store_check(torn, ASSET_STORE_CAPACITY, &check));
    }
    const uint32_t bad_sizes[] = {0, ASSET_HEADER_SIZE - 1, ASSET_STORE_CAPACITY + 1, UINT32_MAX};
    for (unsigned i = 0; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); ++i) {
        memcpy(torn, header, sizeof(torn)); asset_write_u32(torn + 8, bad_sizes[i]); test_header_resign(torn);
        CHECK(asset_store_check(torn, UINT32_MAX, &check));
    }
    memcpy(torn, header, sizeof(torn)); asset_write_u32(torn + 8, ASSET_STORE_CAPACITY); test_header_resign(torn);
    CHECK(!asset_store_check(torn, ASSET_STORE_CAPACITY, &check));
    memcpy(torn, header, sizeof(torn)); asset_write_u32(torn + 4, 2); test_header_resign(torn);
    CHECK(asset_store_check(torn, ASSET_STORE_CAPACITY, &check));
    memcpy(torn, header, sizeof(torn)); asset_write_u32(torn + 16, 0); test_header_resign(torn);
    CHECK(asset_store_check(torn, ASSET_STORE_CAPACITY, &check));

    asset_store_request_t request = {ASSET_STORE_SAVE, info}, decoded;
    uint8_t record[ASSET_STORE_REQUEST_BYTES], broken[ASSET_STORE_REQUEST_BYTES];
    asset_store_stage(record, &request);
    CHECK(!asset_store_request(record, ASSET_STORE_CAPACITY, &decoded));
    CHECK(asset_store_matches(&decoded, &info) && !asset_store_matches(&decoded, NULL));
    for (unsigned field = 0; field < 3; ++field) {
        asset_store_info_t other = info;
        if (field == 0) { ++other.size; } else if (field == 1) { ++other.crc; } else { ++other.sequence; }
        CHECK(!asset_store_matches(&decoded, &other));
    }
    for (unsigned i = 0; i < sizeof(record); ++i) {
        memcpy(broken, record, sizeof(broken)); broken[i] ^= 1;
        CHECK(asset_store_request(broken, ASSET_STORE_CAPACITY, &decoded));
        memset(broken, 0, sizeof(broken)); memcpy(broken, record, i);
        CHECK(asset_store_request(broken, ASSET_STORE_CAPACITY, &decoded));
    }
    CHECK(asset_store_request(record, info.size - 1, &decoded));
    memcpy(broken, record, sizeof(broken)); asset_write_u32(broken + 8, 3); test_request_resign(broken);
    CHECK(asset_store_request(broken, ASSET_STORE_CAPACITY, &decoded));
    request = (asset_store_request_t){ASSET_STORE_ERASE, {0}};
    asset_store_stage(record, &request); CHECK(!asset_store_request(record, ASSET_STORE_CAPACITY, &decoded));
    CHECK(!asset_store_matches(&decoded, &info));
    asset_write_u32(record + 12, 1); test_request_resign(record);
    CHECK(asset_store_request(record, ASSET_STORE_CAPACITY, &decoded));

    for (int psram = 0; psram < 2; ++psram) {
        for (int store = 0; store < 2; ++store) {
            CHECK(asset_store_source(psram, store) == (psram ? ASSET_SOURCE_PSRAM : store ? ASSET_SOURCE_STORE : ASSET_SOURCE_BUILTIN));
        }
    }

    asset_pack_t pack;
    asset_store_times_t times;
    test_budget = -1;
    memset(test_flash, 255, sizeof(test_flash));
    CHECK(!asset_store_save(&test_io, blob.data, &info, &times));
    CHECK(times.erase_ms && times.write_ms && times.verify_ms);
    CHECK(!asset_store_load(&test_io, test_ram, sizeof(test_ram), &pack, &check));
    CHECK(pack.size == info.size && !memcmp(test_ram, blob.data, blob.size));
    /* Stop before each erase/program/read callback. Any committed pack must
     * still pass full validation; payload/header prefixes must never publish. */
    for (int budget = 0; budget < 40; ++budget) {
        memset(test_flash, 255, sizeof(test_flash)); test_calls = 0; test_budget = budget;
        const char *reason = asset_store_save(&test_io, blob.data, &info, &times);
        test_budget = -1;
        const char *load = asset_store_load(&test_io, test_ram, sizeof(test_ram), &pack, &check);
        if (!reason) { CHECK(!load); }
        if (!load) { CHECK(!memcmp(test_ram, blob.data, blob.size)); }
    }
    memset(test_flash, 255, sizeof(test_flash));
    test_corrupt_read = 1; CHECK(asset_store_save(&test_io, blob.data, &info, &times)); test_corrupt_read = 0;
    CHECK(asset_store_load(&test_io, test_ram, sizeof(test_ram), &pack, &check) && !pack.count);
    CHECK(!asset_store_save(&test_io, blob.data, &info, &times));
    test_flash[ASSET_STORE_HEADER_BYTES + blob.size - 1] ^= 1;
    CHECK(asset_store_load(&test_io, test_ram, sizeof(test_ram), &pack, &check) && !pack.count);
    CHECK(!asset_store_erase(&test_io));
    CHECK(asset_store_load(&test_io, test_ram, sizeof(test_ram), &pack, &check));
    info.crc ^= 1; test_calls = 0; test_budget = 0;
    CHECK(asset_store_save(&test_io, blob.data, &info, &times) && !test_calls);
    free(blob.data);
    puts("store PASS: headers, torn commits, bounds, requests/matching, source table, faulted IO and readback corruption");
    return 0;
}
