#include "xflash_core.h"
#include "st7789_dma_diag.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint8_t test_buffer[40000], test_header[5];
static size_t test_jobs[8];
static unsigned test_count, test_selected, test_selects, test_fail;
static void test_select(void *ctx, int active)
{
    (void)ctx;
    CHECK((unsigned)active != test_selected);
    test_selected = (unsigned)active;
    if (active) { ++test_selects; }
}
static int test_exchange(void *ctx, const void *tx, void *rx, size_t n)
{
    (void)ctx;
    CHECK(test_selected && n <= XFLASH_JOB_MAX && test_count < 8);
    if (!test_count) { CHECK(tx && !rx && n <= 5); memcpy(test_header, tx, n); }
    else if (rx) { CHECK((uint8_t *)rx == test_buffer + (test_count - 1) * XFLASH_JOB_MAX); }
    test_jobs[test_count++] = n;
    return test_count == test_fail ? -3 : 0;
}
static void test_reset(void)
{
    test_count = test_selects = test_selected = test_fail = 0;
    memset(test_header, 0, sizeof(test_header));
}
static void test_u32(uint8_t *p, uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i) { p[i] = (uint8_t)(n >> (8 * i)); }
}
int main(void)
{
    const uint8_t jw[] = {0xef, 0x60, 0x18}, issi[] = {0x9d, 0x70, 0x16};
    uint8_t h[24] = {'S', 'F', 'D', 'P', 6, 1, 1, 0xff,
        0x81, 0, 1, 1, 0x20, 0, 0, 0xff, 0, 6, 1, 16, 0x80, 0, 0, 0xff};
    uint8_t b[64] = {0};
    xflash_identity_t id;
    uint32_t a = 0; size_t bytes = 0;
    CHECK(!xflash_bfpt_location(h, sizeof(h), &a, &bytes) && a == 128 && bytes == 64);
    CHECK(xflash_bfpt_location(h, 16, &a, &bytes));
    h[0] = 0; CHECK(xflash_bfpt_location(h, sizeof(h), &a, &bytes)); h[0] = 'S';
    test_u32(b, 0x00022001); test_u32(b + 4, 0x07ffffff);
    b[28] = 12; b[29] = 0x20; b[30] = 15; b[31] = 0x52; b[32] = 16; b[33] = 0xd8;
    xflash_identify(&id, jw, b, sizeof(b));
    CHECK(id.present && id.sfdp && id.bytes == 16777216 && !id.limited && !strcmp(id.name, "W25Q128JW"));
    CHECK(id.erase4 == 0x20 && id.erase32 == 0x52 && id.erase64 == 0xd8);
    test_u32(b + 4, 0x8000001c);
    xflash_identify(&id, jw, b, sizeof(b));
    CHECK(id.bytes == 16777216 && id.physical_bytes == 33554432 && id.limited);
    test_u32(b + 4, 0xffffffff);
    xflash_identify(&id, issi, b, sizeof(b));
    CHECK(!id.sfdp && id.bytes == 4194304 && !strcmp(id.name, "IS25WP032"));
    xflash_identify(&id, issi, NULL, 0);
    CHECK(!id.sfdp && id.bytes == 4194304);
    uint8_t invalid[64]; memset(invalid, 255, sizeof(invalid));
    xflash_identify(&id, issi, invalid, sizeof(invalid));
    CHECK(!id.sfdp && id.bytes == 4194304);
    test_u32(b, 2u << 17); test_u32(b + 4, 0x01ffffff);
    xflash_identify(&id, issi, b, sizeof(b));
    CHECK(id.sfdp && id.physical_bytes == 4194304 && !id.bytes);
    test_u32(b, 0x00022001);
    test_u32(b + 4, 0x01ffffff);
    xflash_identify(&id, issi, b, sizeof(b)); CHECK(id.sfdp && id.bytes == 4194304);
    const uint8_t unknown[] = {0xab, 0xcd, 0x25};
    test_u32(b + 4, 0x8000001b);
    xflash_identify(&id, unknown, b, sizeof(b)); CHECK(id.sfdp && id.bytes == 16777216 && !strcmp(id.name, "unknown"));
    xflash_identify(&id, unknown, NULL, 0); CHECK(id.limited && id.bytes == 16777216);
    const uint8_t absent[][3] = {{0, 0, 0}, {255, 255, 255}};
    for (unsigned i = 0; i < 2; ++i) { xflash_identify(&id, absent[i], b, sizeof(b)); CHECK(!id.present && !id.bytes); }
    xflash_identify(&id, jw, NULL, 0);
    CHECK(xflash_range(&id, id.bytes, 0) && !xflash_range(&id, id.bytes, 1));
    CHECK(!xflash_range(&id, UINT32_MAX, 4096) && !xflash_range(&id, 1, SIZE_MAX));
    xflash_erase_t e;
    CHECK(!xflash_erase_next(&id, 0, 102400, &e) && e.bytes == 65536);
    CHECK(!xflash_erase_next(&id, 65536, 36864, &e) && e.bytes == 32768);
    CHECK(!xflash_erase_next(&id, 98304, 4096, &e) && e.bytes == 4096);
    CHECK(!xflash_erase_next(&id, 4096, 65536, &e) && e.bytes == 4096);
    CHECK(!xflash_erase_next(&id, 32768, 65536, &e) && e.bytes == 32768);
    CHECK(xflash_erase_next(&id, 1, 4096, &e) && xflash_erase_next(&id, 0, 1, &e));
    id.erase64 = id.erase32 = 0;
    CHECK(!xflash_erase_next(&id, 0, 65536, &e) && e.bytes == 4096);
    id.erase4 = 0; CHECK(xflash_erase_next(&id, 0, 4096, &e));
    CHECK(xflash_page_size(0, 600) == 256 && xflash_page_size(255, 600) == 1);
    CHECK(xflash_page_size(257, 3) == 3 && !xflash_page_size(0, 0));
    size_t total = 0;
    while (total < 777) {
        size_t n = xflash_page_size(17 + (uint32_t)total, 777 - total);
        CHECK(n && ((17 + total) & 255) + n <= 256); total += n;
    }
    uint32_t mismatch;
    xflash_pattern(test_buffer, 8192, 512, 42);
    CHECK(!xflash_verify(test_buffer, 8192, 512, 42, &mismatch));
    CHECK(!xflash_verify(test_buffer + 13, 8205, 499, 42, &mismatch));
    test_buffer[119] ^= 1;
    CHECK(xflash_verify(test_buffer, 8192, 512, 42, &mismatch) && mismatch == 8311);
    xflash_io_t io = {NULL, test_select, test_exchange};
    test_reset();
    CHECK(!xflash_command(&io, 0x0b, 0x123456, 1, 1, NULL, test_buffer, sizeof(test_buffer)));
    CHECK(test_selects == 1 && !test_selected && test_count == 4);
    CHECK(!memcmp(test_header, "\x0b\x12\x34\x56\0", 5));
    CHECK(test_jobs[1] == 16383 && test_jobs[2] == 16383 && test_jobs[3] == 7234);
    test_reset(); test_fail = 2;
    CHECK(xflash_command(&io, 0x0b, 0, 1, 1, NULL, test_buffer, 40000) == -3 && !test_selected && test_count == 2);
    test_reset();
    CHECK(!xflash_command(&io, 0x02, 0xabcdef, 1, 0, test_buffer, NULL, 256));
    CHECK(test_selects == 1 && test_jobs[0] == 4 && test_jobs[1] == 256 && !memcmp(test_header, "\x02\xab\xcd\xef", 4));
    test_reset(); CHECK(!xflash_command(&io, 0x06, 0, 0, 0, NULL, NULL, 0) && test_count == 1 && test_header[0] == 6);
    CHECK(st7789_dma_priority_value(0x1f0f0f00, 0, st7789_dma_priority_second(1, 5, 1, 0), 1) == 0x08050001);
    CHECK(st7789_dma_priority_value(0x1f0f0f00, 0, st7789_dma_priority_second(1, 5, 0, 0), 1) == 0x08010001);
    CHECK(st7789_dma_priority_value(0x1f0f0f00, 0, st7789_dma_priority_second(1, 5, 1, 1), 1) == 0x08010001);
    puts("xflash core PASS"); return 0;
}
