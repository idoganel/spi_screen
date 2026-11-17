/* Retained PSRAM pack header: lifecycle, torn/corrupt headers and boot restore.
 * "PSRAM" is a plain array; a reset is modelled by keeping the arrays and running
 * only the boot-time check against them. */
#include "asset_encode.h"
#include "asset_retain.h"
#include "asset_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

#define TEST_CAPACITY 65536U
static uint8_t test_header[ASSET_RETAIN_HEADER_BYTES];
static uint8_t test_psram[TEST_CAPACITY];

/* Reference bit-serial CRC32 (the implementation used before the nibble table). */
static uint32_t test_crc_reference(const uint8_t *p, size_t size, int pack)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= pack && i >= 28 && i < 32 ? 0U : p[i];
        for (unsigned bit = 0; bit < 8; ++bit) { crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U))); }
    }
    return ~crc;
}

static asset_blob_t test_make_pack(void)
{
    static uint8_t rgb[240U * 240U * 3U];
    asset_encoder_t encoder;
    asset_blob_t blob = {0};
    CHECK(asset_encode_begin(&encoder, "clip", ASSET_VIDEO, 240, 240, 30, 0, 0, 0, 1));
    CHECK(asset_encode_frame(&encoder, rgb));
    CHECK(asset_encode_finish(&encoder, NULL, &blob));
    CHECK(blob.size > ASSET_HEADER_SIZE && blob.size < TEST_CAPACITY);
    return blob;
}

/* The upload sequence the firmware runs, minus the cache flushes. */
static void test_upload(const asset_blob_t *blob)
{
    asset_pack_t pack;
    uint32_t sequence = asset_retain_next_sequence(test_header);
    asset_retain_begin(test_header, sequence);
    memcpy(test_psram, blob->data, blob->size);
    CHECK(!asset_pack_open(&pack, test_psram, blob->size));
    asset_retain_commit(test_header, (uint32_t)blob->size, asset_read_u32(test_psram + 28), sequence);
}

static void test_rewrite(unsigned offset, uint32_t value)
{
    asset_write_u32(test_header + offset, value);
}

int main(void)
{
    /* The faster CRC must match the bit-serial one on every length edge. */
    static uint8_t crc_data[300];
    for (unsigned i = 0; i < sizeof(crc_data); ++i) { crc_data[i] = (uint8_t)(i * 37U + 11U); }
    CHECK(asset_crc32("123456789", 9) == 0xcbf43926U);
    for (size_t n = 0; n <= sizeof(crc_data); ++n) {
        CHECK(asset_crc32(crc_data, n) == test_crc_reference(crc_data, n, 0));
        CHECK(asset_pack_crc32(crc_data, n) == test_crc_reference(crc_data, n, 1));
    }

    asset_blob_t blob = test_make_pack();
    asset_retain_info_t info;
    asset_pack_t pack;
    asset_error_t error;

    /* Header geometry matches the firmware layout: 32-byte aligned, pack follows. */
    CHECK(ASSET_RETAIN_HEADER_BYTES == ASSET_PSRAM_HEADER_BYTES);
    CHECK(ASSET_PSRAM_BASE == ASSET_PSRAM_HEADER + 64U && ASSET_PSRAM_BASE % 32U == 0);

    /* Valid and invalid magic: garbage and zeros mean "no header", not corruption. */
    memset(test_header, 0xa5, sizeof(test_header));
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_NONE);
    asset_retain_clear(test_header);
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_NONE);
    CHECK(asset_retain_next_sequence(test_header) == 1);

    test_upload(&blob);
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_OK);
    CHECK(info.size == blob.size && info.sequence == 1 && info.crc == asset_read_u32(blob.data + 28));
    CHECK(asset_read_u32(test_header) == ASSET_RETAIN_MAGIC);
    CHECK(asset_read_u32(test_header + 60) == ~ASSET_RETAIN_MAGIC);

    /* Magic present but inverse wrong, or version wrong with a re-sealed CRC. */
    uint8_t good[ASSET_RETAIN_HEADER_BYTES];
    memcpy(good, test_header, sizeof(good));
    test_rewrite(60, 0);
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_BAD_MAGIC);
    memcpy(test_header, good, sizeof(good));
    test_rewrite(0, ASSET_RETAIN_MAGIC ^ 1U);
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_NONE);
    memcpy(test_header, good, sizeof(good));
    test_rewrite(4, 2);
    test_rewrite(56, asset_crc32(test_header, 56));
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_BAD_VERSION);
    memcpy(test_header, good, sizeof(good));
    test_rewrite(8, 7);
    test_rewrite(56, asset_crc32(test_header, 56));
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_BAD_STATE);

    /* Bad header CRC: every single-bit flip in the protected area is caught. */
    for (unsigned bit = 0; bit < 56U * 8U; ++bit) {
        memcpy(test_header, good, sizeof(good));
        test_header[bit / 8U] ^= (uint8_t)(1U << (bit % 8U));
        asset_retain_status_t status = asset_retain_check(test_header, TEST_CAPACITY, &info);
        CHECK(status == ASSET_RETAIN_BAD_CRC || (bit < 32U && status == ASSET_RETAIN_NONE));
    }
    memcpy(test_header, good, sizeof(good));
    test_header[56] ^= 1;
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_BAD_CRC);
    CHECK(asset_retain_next_sequence(test_header) == 1);

    /* Size larger than capacity, or smaller than a pack header (sealed headers). */
    memcpy(test_header, good, sizeof(good));
    CHECK(asset_retain_check(test_header, (uint32_t)blob.size - 1U, &info) == ASSET_RETAIN_BAD_SIZE);
    CHECK(asset_retain_check(test_header, (uint32_t)blob.size, &info) == ASSET_RETAIN_OK);
    asset_retain_commit(test_header, ASSET_HEADER_SIZE - 1U, 0, 5);
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_BAD_SIZE);
    asset_retain_commit(test_header, TEST_CAPACITY + 1U, 0, 5);
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_BAD_SIZE);
    CHECK(asset_retain_next_sequence(test_header) == 6);

    /* Upload starts, a reset happens: the boot check sees an invalid header, and
     * the new header carries the next sequence even though the data is half-written. */
    memcpy(test_header, good, sizeof(good));
    memset(test_psram, 0, sizeof(test_psram));
    uint32_t sequence = asset_retain_next_sequence(test_header);
    CHECK(sequence == 2);
    asset_retain_begin(test_header, sequence);
    memcpy(test_psram, blob.data, blob.size / 2U);
    /* --- reset: only the boot check runs --- */
    CHECK(asset_retain_restore(test_header, test_psram, TEST_CAPACITY, &pack, &info, &error) ==
          ASSET_RETAIN_INTERRUPTED);
    CHECK(!pack.count && info.sequence == 2);
    CHECK(asset_retain_next_sequence(test_header) == 3);

    /* Successful commit: restore re-validates the retained bytes and yields a pack. */
    test_upload(&blob);
    CHECK(asset_retain_check(test_header, TEST_CAPACITY, &info) == ASSET_RETAIN_OK && info.sequence == 3);
    CHECK(asset_retain_restore(test_header, test_psram, TEST_CAPACITY, &pack, &info, &error) ==
          ASSET_RETAIN_OK);
    CHECK(error == ASSET_OK && pack.count == 1 && pack.size == blob.size && pack.data == test_psram);
    asset_entry_t entry;
    CHECK(!asset_pack_find(&pack, "clip", &entry) && entry.type == ASSET_VIDEO);

    /* Decayed PSRAM behind a perfectly valid header is caught by full validation. */
    for (size_t at = 0; at < blob.size; at += 7) {
        test_psram[at] ^= 0x10;
        asset_retain_status_t status = asset_retain_restore(test_header, test_psram, TEST_CAPACITY,
                                                            &pack, &info, &error);
        CHECK(status == ASSET_RETAIN_PACK_INVALID || status == ASSET_RETAIN_PACK_CRC);
        CHECK(!pack.count);
        test_psram[at] ^= 0x10;
    }
    CHECK(asset_retain_restore(test_header, test_psram, TEST_CAPACITY, &pack, &info, &error) ==
          ASSET_RETAIN_OK);
    /* A different valid pack under a stale header: committed CRC does not match. */
    test_psram[28] ^= 1;
    CHECK(asset_retain_restore(test_header, test_psram, TEST_CAPACITY, &pack, &info, &error) ==
          ASSET_RETAIN_PACK_CRC);
    test_psram[28] ^= 1;

    /* Forget: header zeroed, restore reports none, bytes are left alone. */
    asset_retain_clear(test_header);
    CHECK(asset_retain_restore(test_header, test_psram, TEST_CAPACITY, &pack, &info, &error) ==
          ASSET_RETAIN_NONE);
    CHECK(!pack.count && !asset_pack_open(&pack, test_psram, blob.size));
    CHECK(asset_retain_next_sequence(test_header) == 1);

    /* Sequence wraps past zero, never reusing 0. */
    asset_retain_commit(test_header, (uint32_t)blob.size, asset_read_u32(test_psram + 28), UINT32_MAX);
    CHECK(asset_retain_next_sequence(test_header) == 1);

    /* A torn begin() over a committed header (old and new words mixed) never validates
     * as committed: every prefix of the new header is rejected or reports interrupted. */
    uint8_t committed[ASSET_RETAIN_HEADER_BYTES], started[ASSET_RETAIN_HEADER_BYTES];
    asset_retain_commit(committed, (uint32_t)blob.size, asset_read_u32(test_psram + 28), 4);
    asset_retain_begin(started, 5);
    for (unsigned cut = 0; cut <= ASSET_RETAIN_HEADER_BYTES; cut += 4) {
        memcpy(test_header, committed, sizeof(committed));
        memcpy(test_header, started, cut);
        asset_retain_status_t status = asset_retain_check(test_header, TEST_CAPACITY, &info);
        /* Words 0..7 (magic, version) are identical, so a cut there is still the old header. */
        CHECK(status != ASSET_RETAIN_OK || cut <= 8U);
    }

    CHECK(asset_retain_status_string(ASSET_RETAIN_NONE)[0] == 'n');
    free(blob.data);
    puts("asset retain PASS: magic/CRC/size, interrupted upload, commit, decay, forget, nibble CRC");
    return 0;
}
