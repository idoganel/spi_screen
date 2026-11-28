#include "asset_http.h"
#include "wifi_join.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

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
