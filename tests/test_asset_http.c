#include "asset_http.h"
#include "wifi_join.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint8_t test_http_pack[32768], test_http_storage[sizeof(test_http_pack)];

/* Alternating image formats leave some descriptors and entry ends unaligned. */
static uint32_t test_http_images(uint32_t count, uint32_t side)
{
    uint8_t *p = test_http_pack;
    memset(p, 0, sizeof(test_http_pack));
    memcpy(p, "SPASSET1", 8);
    asset_write_u32(p + 8, 1);
    asset_write_u32(p + 16, count);
    asset_write_u32(p + 20, ASSET_ENTRY_SIZE);
    asset_write_u32(p + 24, ASSET_HEADER_SIZE);
    uint32_t pos = ASSET_HEADER_SIZE + count * ASSET_ENTRY_SIZE;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *m = p + ASSET_HEADER_SIZE + i * ASSET_ENTRY_SIZE;
        uint32_t format = i % 2 ? ASSET_RGB565A8 : ASSET_RGB565;
        uint32_t pixels = side * side * (i % 2 ? 3U : 2U);
        uint32_t bytes = ASSET_BLOCK_SIZE + pixels;
        CHECK(pos + bytes <= sizeof(test_http_pack));
        snprintf((char *)m, 32, "image_%lu", (unsigned long)i);
        const uint32_t fields[] = {ASSET_IMAGE, side, side, 1, 30, 1, format, 0, pos, bytes, 0, 1};
        memcpy(m + 32, fields, sizeof(fields));
        asset_write_u32(p + pos, ASSET_RAW);
        asset_write_u32(p + pos + 4, pixels);
        asset_write_u32(p + pos + 8, ASSET_BLOCK_SIZE);
        memset(p + pos + ASSET_BLOCK_SIZE, (int)i, pixels);
        asset_write_u32(m + 72, asset_crc32(p + pos, bytes));
        pos += bytes;
    }
    asset_write_u32(p + 12, pos);
    asset_write_u32(p + 28, asset_pack_crc32(p, pos));
    return pos;
}

static void test_http_receive(asset_http_cursor_t *c, uint32_t size, uint32_t chunk)
{
    static uint32_t seed = 1234567;
    CHECK(!asset_http_begin(c, test_http_storage, sizeof(test_http_storage), size));
    CHECK(!asset_http_write(c, test_http_pack, 0));
    while (c->received < size) {
        uint32_t n = chunk;
        if (!n) {
            seed = seed * 1664525U + 1013904223U;
            n = 1 + (seed >> 21);
        }
        if (n > size - c->received) { n = size - c->received; }
        CHECK(!asset_http_write(c, test_http_pack + c->received, n));
        if (c->received <= ASSET_HEADER_SIZE) {
            CHECK(c->crcs.whole == asset_pack_crc32(test_http_pack, c->received));
        }
    }
}

static void test_http_valid(uint32_t size, uint32_t chunk)
{
    asset_http_cursor_t c;
    asset_pack_t view;
    test_http_receive(&c, size, chunk);
    CHECK(c.crcs.whole == asset_pack_crc32(test_http_pack, size));
    CHECK(c.crcs.index == asset_read_u32(test_http_pack + 16));
    for (uint32_t i = 0; i < c.crcs.index; ++i) {
        const uint8_t *m = test_http_pack + ASSET_HEADER_SIZE + i * ASSET_ENTRY_SIZE;
        CHECK(c.crcs.entry[i] == asset_crc32(test_http_pack + asset_read_u32(m + 64), asset_read_u32(m + 68)));
    }
    CHECK(asset_http_finish(&c, &view) == ASSET_OK && view.count == c.crcs.index);
    CHECK(view.data == test_http_storage && !memcmp(view.data, test_http_pack, size));
}

static void test_http_invalid(uint32_t size)
{
    asset_http_cursor_t c;
    asset_pack_t view;
    asset_error_t expected = asset_pack_open(&view, test_http_pack, size);
    CHECK(expected != ASSET_OK);
    test_http_receive(&c, size, 7);
    CHECK(asset_http_finish(&c, &view) == expected && !view.data && !view.count);
}

static void test_http_crcs(void)
{
    /* Each split inside a field, at a boundary, or inside an odd-length
     * payload. A partial entry must not yet contribute to the whole CRC. */
    uint32_t small = test_http_images(4, 3);
    for (uint32_t split = 1; split < small; ++split) {
        asset_http_cursor_t c;
        asset_pack_t view;
        CHECK(!asset_http_begin(&c, test_http_storage, sizeof(test_http_storage), small));
        CHECK(!asset_http_write(&c, test_http_pack, split));
        uint32_t prefix = c.crcs.remaining ? asset_read_u32(test_http_pack + ASSET_HEADER_SIZE +
                                                            c.crcs.index * ASSET_ENTRY_SIZE + 64) : split;
        CHECK(c.crcs.whole == asset_pack_crc32(test_http_pack, prefix));
        CHECK(!asset_http_write(&c, test_http_pack + split, small - split));
        CHECK(c.crcs.whole == asset_pack_crc32(test_http_pack, small));
        CHECK(!asset_http_finish(&c, &view));
    }
    uint32_t size = test_http_images(4, 29);
    for (uint32_t n = 1; n <= 4096; ++n) { test_http_valid(size, n); }
    for (unsigned i = 0; i < 256; ++i) { test_http_valid(size, 0); }
    test_http_valid(test_http_images(ASSET_MAX_ENTRIES, 1), 1);

    size = test_http_images(4, 1);
    test_http_valid(size, size);
    for (uint32_t i = 0; i < size; ++i) {
        test_http_pack[i] ^= 1;
        test_http_invalid(size);
        test_http_pack[i] ^= 1;
    }
    for (unsigned i = 0; i <= 5; ++i) {
        asset_http_cursor_t c;
        asset_pack_t view;
        test_http_receive(&c, size, 31);
        if (!i) { c.crcs.whole ^= 1; }
        else if (i == 5) { --c.crcs.index; }
        else { c.crcs.entry[i - 1] ^= 1; }
        CHECK(asset_http_finish(&c, &view) == ASSET_ERR_CRC && !view.data && !view.count);
    }

    /* A correct outer CRC must never hide a stale entry CRC or change
     * the validator's error precedence for malformed manifest fields. */
    const uint32_t cases[][2] = {
        {16, UINT32_MAX}, {16, ASSET_MAX_ENTRIES}, {16, 0},
        {32 + 64, UINT32_MAX}, {32 + 68, UINT32_MAX}, {32 + 68, 0}, {32 + 72, 0},
        {112 + 64, 365}, {112 + 64, 367}, {272 + 68, 14}, {272 + 68, 16}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        size = test_http_images(4, 1);
        asset_write_u32(test_http_pack + cases[i][0], cases[i][1]);
        test_http_invalid(size); /* stale outer CRC */
        asset_write_u32(test_http_pack + 28, asset_pack_crc32(test_http_pack, size));
        test_http_invalid(size);
    }
    size = test_http_images(4, 1);
    test_http_pack[size - 1] ^= 1;
    asset_write_u32(test_http_pack + 28, asset_pack_crc32(test_http_pack, size));
    test_http_invalid(size);

    /* Even with both CRCs correct, a first-frame SKIP must fail. */
    size = test_http_images(4, 1);
    uint8_t *m = test_http_pack + ASSET_HEADER_SIZE;
    uint8_t *block = test_http_pack + asset_read_u32(m + 64);
    asset_write_u32(block, ASSET_SKIP);
    asset_write_u32(m + 72, asset_crc32(block, asset_read_u32(m + 68)));
    asset_write_u32(test_http_pack + 28, asset_pack_crc32(test_http_pack, size));
    test_http_invalid(size);
}

static int parse(const char *text, size_t split, asset_http_t *r)
{
    size_t used = 0; asset_http_init(r);
    int error = asset_http_headers(r, text, split, &used, 4096);
    CHECK(used <= split);
    if (!error) { error = asset_http_headers(r, text + split, strlen(text) - split, &used, 4096); }
    return error;
}
int main(void)
{
    test_http_crcs();
    asset_http_t r;
    const char *text = "POST /pack HTTP/1.1\r\nHost: fixture\r\ncontent-length: 126\r\n\r\nbody";
    for (size_t i = 0; i < strlen(text) - 4; ++i) {
        CHECK(!parse(text, i, &r) && r.ready && r.length == 126 && r.route == ASSET_HTTP_PACK);
    }
    asset_http_init(&r);
    for (size_t i = 0; i < strlen(text) - 4; ++i) {
        size_t consumed = 0; CHECK(!asset_http_headers(&r, text + i, 1, &consumed, 4096)); CHECK(consumed == 1);
    }
    CHECK(r.ready);
    const struct { const char *text; int error; } cases[] = {
        {"POST /pack HTTP/1.1\r\n\r\n", 411},
        {"POST /pack HTTP/1.1\r\nContent-Length: 4097\r\n\r\n", 413},
        {"POST /pack HTTP/1.1\r\nContent-Length: 4294967296\r\n\r\n", 400},
        {"POST /pack HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 400},
        {"POST /pack HTTP/1.1\r\nContent-Length: 31\r\n\r\n", 400},
        {"POST /pack HTTP/1.1\r\nContent-Length: 32\r\nContent-Length: 32\r\n\r\n", 400},
        {"POST /pack HTTP/1.1\r\nContent-Length: 32\r\nTransfer-Encoding: chunked\r\n\r\n", 400},
        {"POST /pack HTTP/1.1\r\nContent-Length: 32\r\nExpect: 100-continue\r\n\r\n", 400},
        {"POST /play?id=Demo_1&loops=1000 HTTP/1.1\r\nContent-Length: 0\r\n\r\n", 0},
        {"POST /play?loops=2&id=Demo_1 HTTP/1.1\r\n\r\n", 0},
        {"POST /play?id=x&id=y HTTP/1.1\r\n\r\n", 400},
        {"POST /play?id=x&loops=0 HTTP/1.1\r\n\r\n", 400},
        {"POST /play?id=x&loops=1001 HTTP/1.1\r\n\r\n", 400},
        {"POST /play?id=x%20y HTTP/1.1\r\n\r\n", 400},
        {"POST /play?id=x& HTTP/1.1\r\n\r\n", 400},
        {"POST /play?id=x&bad=1 HTTP/1.1\r\n\r\n", 400},
        {"POST /play HTTP/1.1\r\n\r\n", 400},
        {"GET /status HTTP/1.1\r\n\r\n", 0},
        {"POST /save HTTP/1.1\r\nContent-Length: 0\r\n\r\n", 0},
        {"POST /save HTTP/1.1\r\n\r\n", 0},
        {"POST /asset/stop HTTP/1.1\r\n\r\n", 0},
        {"POST /asset/stop HTTP/1.1\r\nContent-Length: 0\r\n\r\n", 0},
        {"POST /asset/stop HTTP/1.1\r\nContent-Length: 1\r\n\r\n", 400},
        {"POST /asset/stop?x=1 HTTP/1.1\r\n\r\n", 404},
        {"GET /asset/stop HTTP/1.1\r\n\r\n", 404},
        {"POST /save HTTP/1.1\r\nContent-Length: 1\r\n\r\n", 400},
        {"POST /save?x=1 HTTP/1.1\r\n\r\n", 404},
        {"GET /save HTTP/1.1\r\n\r\n", 404},
        {"GET /status?x=1 HTTP/1.1\r\n\r\n", 404},
        {"GET /pack HTTP/1.1\r\n\r\n", 404},
        {"POST /play?id=x HTTP/1.1\r\nContent-Length: 1\r\n\r\n", 400},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        for (size_t split = 0; split <= strlen(cases[i].text); ++split) {
            CHECK(parse(cases[i].text, split, &r) == cases[i].error);
        }
    }
    char huge[ASSET_HTTP_HEADERS + 1]; memset(huge, 'A', sizeof(huge)); huge[sizeof(huge)-1] = 0;
    CHECK(parse(huge, 0, &r) == 431);
    asset_http_init(&r); size_t consumed;
    CHECK(asset_http_headers(&r, "GET /\0", 6, &consumed, 4096) == 400);

    /* Use the real pack-open path; test every short body and every cursor
     * boundary, with canaries proving rejected writes never touch PSRAM. */
    /* Canonical one-pixel native RGB565 pack constructed independently. */
    uint8_t pack[126] = {0}; memcpy(pack, "SPASSET1", 8);
    const uint32_t header[] = {1,126,1,80,32,0}; memcpy(pack+8, header, sizeof(header));
    memcpy(pack+32, "fixture", 7);
    uint32_t fields[] = {3,1,1,1,30,1,2,0,112,14,0,1}; memcpy(pack+64, fields, sizeof(fields));
    const uint32_t block[] = {2,2,12}; memcpy(pack+112, block, sizeof(block)); pack[125] = 0xf8;
    uint32_t crc = asset_crc32(pack+112,14); memcpy(pack+104,&crc,4);
    crc = asset_crc32(pack,sizeof(pack)); memcpy(pack+28,&crc,4);
    uint8_t storage[128]; memset(storage, 0xa5, sizeof(storage));
    asset_http_cursor_t cursor; asset_pack_t view;
    CHECK(asset_http_begin(&cursor, storage+1,126,127));
    CHECK(asset_http_begin(&cursor, storage+1,126,31));
    CHECK(!asset_http_begin(&cursor, storage+1,126,126));
    for (unsigned i = 0; i < 126; ++i) {
        CHECK(asset_http_finish(&cursor,&view) == ASSET_ERR_BOUNDS);
        CHECK(!asset_http_write(&cursor,pack+i,1));
    }
    CHECK(!asset_http_finish(&cursor,&view) && view.count == 1);
    CHECK(asset_http_write(&cursor,pack,1));
    CHECK(storage[0] == 0xa5 && storage[127] == 0xa5);
    storage[126] ^= 1; CHECK(asset_http_finish(&cursor,&view) == ASSET_ERR_CRC && !view.count);
    cursor.received = UINT32_MAX; CHECK(asset_http_write(&cursor,pack,1));

    wifi_join_t join; char line[256];
    strcpy(line, "WIFI JOIN WPA2 66697874757265 73796e746865746963");
    size_t length = strlen(line); CHECK(wifi_join_parse(line, &join) && join.ssid_len == 7);
    for (size_t i=0;i<length;++i) { CHECK(line[i] == 0); }
    wifi_join_zero(&join,sizeof(join));
    strcpy(line,"WIFI JOIN fixture synthetic"); CHECK(wifi_join_parse(line,&join) && join.password_len == 9);
    strcpy(line,"WIFI JOIN WPA2 00 00"); length=strlen(line); CHECK(!wifi_join_parse(line,&join));
    for (size_t i=0;i<length;++i) { CHECK(line[i] == 0); }
    for (size_t i=0;i<sizeof(join);++i) { CHECK(((uint8_t *)&join)[i] == 0); }
    puts("HTTP split headers/query/length, bounded streaming/short body/CRC and credential erasure PASS");
    return 0;
}
