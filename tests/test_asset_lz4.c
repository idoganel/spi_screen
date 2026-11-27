#include "asset_lz4.h"
#include "asset_pack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "LZ4 line %d: %s\n", __LINE__, #expr); exit(1); } } while (0)
int LZ4_compress_default(const char *src, char *dst, int size, int capacity);
typedef int (*test_decoder_t)(const char *, char *, int, int);
static char test_reference[65538], test_custom[65538];
static uint32_t test_seed = 0xba568241;
static unsigned test_cases, test_rejected;

static uint32_t test_random(void)
{
    test_seed ^= test_seed << 13;
    test_seed ^= test_seed >> 17;
    test_seed ^= test_seed << 5;
    return test_seed;
}

static void test_compare(const char *input, int size, int capacity, int valid)
{
    CHECK(capacity >= 0 && capacity <= 65536);
    memset(test_reference, 0xa5, (size_t)capacity + 2);
    memset(test_custom, 0xa5, (size_t)capacity + 2);
    int stock = LZ4_decompress_safe(input, test_reference + 1, size, capacity);
    int fast = asset_lz4_decode(input, test_custom + 1, size, capacity);
    if (stock != fast || (stock >= 0 && memcmp(test_reference + 1, test_custom + 1, (size_t)stock))) {
        fprintf(stderr, "LZ4 mismatch case=%u size=%d cap=%d stock=%d fast=%d\n",
            test_cases, size, capacity, stock, fast);
        exit(1);
    }
    if (valid) { CHECK(stock == capacity); }
    CHECK((unsigned char)test_custom[0] == 0xa5 && (unsigned char)test_custom[capacity + 1] == 0xa5);
    ++test_cases;
    test_rejected += stock < 0;
}

static void test_fuzz(void)
{
    char raw[2048], compressed[2100];
    for (unsigned i = 0; i < 30000; ++i) {
        int size = (int)(test_random() % 256);
        for (int n = 0; n < size; ++n) { compressed[n] = (char)test_random(); }
        test_compare(compressed, size, (int)(test_random() % 1024), 0);
    }
    for (unsigned i = 0; i < 5000; ++i) {
        int size = (int)(test_random() % sizeof(raw)) + 1;
        int period = (int)(test_random() % 32) + 1;
        for (int n = 0; n < size; ++n) {
            raw[n] = n >= period && test_random() % 8 ? raw[n - period] : (char)test_random();
        }
        int bytes = LZ4_compress_default(raw, compressed, size, sizeof(compressed));
        CHECK(bytes > 0);
        test_compare(compressed, bytes, size, 1);
        test_compare(compressed, bytes - 1, size, 0);
        test_compare(compressed, bytes, size - 1, 0);
        test_compare(compressed, bytes, size + 1, 0);
        unsigned index = test_random() % (unsigned)bytes;
        compressed[index] ^= (char)(1u << (test_random() % 8));
        test_compare(compressed, bytes, size, 0);
    }
}

static void test_pack(const char *path, int bench)
{
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL && fseek(file, 0, SEEK_END) == 0);
    long length = ftell(file);
    CHECK(length > 0 && fseek(file, 0, SEEK_SET) == 0);
    uint8_t *data = malloc((size_t)length);
    CHECK(data && fread(data, 1, (size_t)length, file) == (size_t)length);
    CHECK(fclose(file) == 0);
    asset_pack_t pack;
    CHECK(asset_pack_open(&pack, data, (size_t)length) == ASSET_OK);
    asset_block_t *blocks = NULL;
    size_t count = 0, capacity = 0;
    for (uint32_t i = 0; i < pack.count; ++i) {
        asset_entry_t entry;
        CHECK(asset_pack_entry(&pack, i, &entry) == ASSET_OK);
        if (entry.type == ASSET_AUDIO) { continue; }
        for (uint32_t frame = 0; frame < entry.frames; ++frame) {
            for (uint32_t band = 0; band < entry.blocks_per_frame; ++band) {
                asset_block_t block;
                CHECK(asset_entry_block(&entry, frame, band, &block) == ASSET_OK);
                if (block.codec != ASSET_LZ4) { continue; }
                test_compare((const char *)block.data, (int)block.size, (int)block.raw_size, 1);
                if (!bench || entry.type != ASSET_VIDEO) { continue; }
                if (count == capacity) {
                    capacity = capacity ? 2 * capacity : 256;
                    asset_block_t *grown = realloc(blocks, capacity * sizeof(*blocks));
                    CHECK(grown);
                    blocks = grown;
                }
                blocks[count++] = block;
            }
        }
    }
    if (bench) {
        const test_decoder_t decoder[] = {LZ4_decompress_safe, asset_lz4_decode};
        CHECK(count > 0);
        for (unsigned d = 0; d < 2; ++d) {
            clock_t start = clock(), elapsed;
            uint64_t bytes = 0;
            do {
                for (size_t i = 0; i < count; ++i) {
                    const asset_block_t *b = &blocks[i];
                    CHECK(decoder[d]((const char *)b->data, test_custom, (int)b->size,
                                  (int)b->raw_size) == (int)b->raw_size);
                    bytes += b->raw_size;
                }
                elapsed = clock() - start;
            } while (elapsed < CLOCKS_PER_SEC / 2);
            printf("%s %s %.1f MB/s (%zu LZ4 video bands)\n", path, d ? "custom" : "reference",
                (double)bytes * CLOCKS_PER_SEC / (1000000.0 * (double)elapsed), count);
        }
    }
    free(blocks);
    free(data);
}

int main(int argc, char **argv)
{
    int bench = argc > 1 && !strcmp(argv[1], "--bench");
    if (argc == 1) { test_fuzz(); }
    for (int arg = 1 + bench; arg < argc; ++arg) { test_pack(argv[arg], bench); }
    printf("LZ4 equivalence passed cases=%u rejected=%u\n", test_cases, test_rejected);
    return 0;
}
