#include "asset_http.h"
#include <ctype.h>
#include <string.h>
#if CC35_SIV_OTA
#include "siv_ota.h"
#endif

void asset_http_init(asset_http_t *r) { memset(r, 0, sizeof(*r)); r->loops = 1; }
static int asset_http_decimal(const char *s, uint32_t *out)
{
    uint32_t n = 0;
    if (!*s) { return 0; }
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || n > (UINT32_MAX - (unsigned)(*s - '0')) / 10U) { return 0; }
        n = n * 10U + (unsigned)(*s - '0');
    }
    *out = n; return 1;
}
#if !CC35_OTA_LITE
static int asset_http_query(asset_http_t *r, char *query)
{
    unsigned seen = 0;
    while (query && *query) {
        char *next = strchr(query, '&');
        if (next) { *next++ = 0; if (!*next) { return 0; } }
        if (!strncmp(query, "id=", 3)) {
            char *id = query + 3; size_t n = strlen(id);
            if ((seen & 1) || !n || n >= sizeof(r->id)) { return 0; }
            for (size_t i = 0; i < n; ++i) {
                unsigned char c = (unsigned char)id[i];
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-')) { return 0; }
            }
            memcpy(r->id, id, n + 1); seen |= 1;
        } else if (!strncmp(query, "loops=", 6)) {
            if ((seen & 2) || !asset_http_decimal(query + 6, &r->loops) || !r->loops || r->loops > 1000) { return 0; }
            seen |= 2;
        } else { return 0; }
        query = next;
    }
    return (seen & 1) != 0;
}
#endif
static int asset_http_parse(asset_http_t *r, uint32_t capacity)
{
    char *line = r->header, *end = strstr(line, "\r\n"), *target, *version;
    if (!end) { return 400; } *end = 0;
    target = strchr(line, ' ');
    if (!target) { return 400; } *target++ = 0;
    version = strchr(target, ' ');
    if (!version) { return 400; } *version++ = 0;
    if (strcmp(version, "HTTP/1.1") && strcmp(version, "HTTP/1.0")) { return 400; }
    char *query = strchr(target, '?');
    if (query) { *query++ = 0; }
#if !CC35_OTA_LITE
    if (!strcmp(line, "POST") && !strcmp(target, "/pack") && !query) { r->route = ASSET_HTTP_PACK; } else
#endif
    if (!strcmp(line, "GET") && !strcmp(target, "/status") && !query) { r->route = ASSET_HTTP_STATUS; }
#if !CC35_OTA_LITE
    else if (!strcmp(line, "POST") && !strcmp(target, "/save") && !query) { r->route = ASSET_HTTP_SAVE; }
#if CC35_PLAY_STOP
    else if (!strcmp(line, "POST") && !strcmp(target, "/asset/stop") && !query) { r->route = ASSET_HTTP_STOP; }
#endif
    else if (!strcmp(line, "POST") && !strcmp(target, "/play") && asset_http_query(r, query)) { r->route = ASSET_HTTP_PLAY; }
#endif
#if CC35_SIV_OTA
    else if (!strcmp(line, "POST") && (!strcmp(target, "/ota/verify")
#if CC35_OTA_INSTALL
             || !strcmp(target, "/ota/install")
#endif
             )) {
        r->route = ASSET_HTTP_OTA_VERIFY;
#if CC35_OTA_INSTALL
        if (!strcmp(target, "/ota/install")) { r->route = ASSET_HTTP_OTA_INSTALL; }
#endif
        if (query) {
            if (strncmp(query, "rate=", 5) || !siv_ota_parse_rate(query + 5, &r->rate)) { return 400; }
            r->has_rate = 1;
        }
    }
#if CC35_OTA_INSTALL
    else if (!query && !strcmp(line, "GET") && !strcmp(target, "/ota/status")) {
        r->route = ASSET_HTTP_OTA_STATUS;
    } else if (!query && !strcmp(line, "POST") && !strcmp(target, "/ota/accept")) {
        r->route = ASSET_HTTP_OTA_ACCEPT;
    } else if (!query && !strcmp(line, "POST") && !strcmp(target, "/ota/reject")) {
        r->route = ASSET_HTTP_OTA_REJECT;
    } else if (!query && !strcmp(line, "POST") && !strcmp(target, "/ota/reboot")) {
        r->route = ASSET_HTTP_OTA_REBOOT;
    }
#if !CC35_OTA_LITE
    else if (!query && !strcmp(line, "POST") && !strcmp(target, "/ota/erase")) {
        r->route = ASSET_HTTP_OTA_ERASE;
    }
#endif
#endif
#endif
    else { return !strcmp(target, "/play") ? 400 : 404; }
    unsigned has_length = 0;
    for (line = end + 2; *line;) {
        end = strstr(line, "\r\n");
        if (!end) { return 400; }
        if (end == line) { break; }
        *end = 0;
        char *value = strchr(line, ':');
        if (!value || value == line) { return 400; } *value++ = 0;
        for (char *p = line; *p; ++p) {
            if (!(isalnum((unsigned char)*p) || *p == '-')) { return 400; }
            *p = (char)tolower((unsigned char)*p);
        }
        while (*value == ' ' || *value == '\t') { ++value; }
        char *tail = value + strlen(value);
        while (tail > value && (tail[-1] == ' ' || tail[-1] == '\t')) { *--tail = 0; }
        if (!strcmp(line, "content-length")) {
            if (has_length++ || !asset_http_decimal(value, &r->length)) { return 400; }
        } else if (!strcmp(line, "transfer-encoding") || !strcmp(line, "expect")) { return 400; }
        line = end + 2;
    }
    if (r->route == ASSET_HTTP_PACK) {
        if (!has_length) { return 411; }
        if (r->length > capacity) { return 413; }
        if (r->length < ASSET_HEADER_SIZE) { return 400; }
    }
#if CC35_SIV_OTA
    else if (r->route == ASSET_HTTP_OTA_VERIFY
#if CC35_OTA_INSTALL
             || r->route == ASSET_HTTP_OTA_INSTALL
#endif
             ) {
        if (!has_length) { return 411; }
        uint32_t limit = SIV_OTA_BODY_MAX;
#if CC35_OTA_INSTALL
        if (r->route == ASSET_HTTP_OTA_INSTALL) { limit = SIV_OTA_INSTALL_BODY_MAX; }
#endif
        if (r->length > limit) { return 413; }
        if (r->length < SIV_HEADER_BYTES + SIV_BLOCK + 1) { return 400; }
    }
#endif
    else if (r->length) { return 400; }
    return 0;
}
int asset_http_headers(asset_http_t *r, const void *data, size_t size, size_t *consumed, uint32_t capacity)
{
    const unsigned char *bytes = data;
    *consumed = 0;
    if (r->error) { return r->error; }
    if (r->ready) { return 0; }
    while (*consumed < size) {
        unsigned char c = bytes[(*consumed)++];
        if (!c || (c < 32 && c != '\r' && c != '\n' && c != '\t') || c > 126) { return r->error = 400; }
        if (r->used + 1 >= sizeof(r->header)) { return r->error = 431; }
        r->header[r->used++] = (char)c; r->header[r->used] = 0;
        if (r->used >= 4 && !memcmp(r->header + r->used - 4, "\r\n\r\n", 4)) {
            r->error = asset_http_parse(r, capacity); r->ready = !r->error; return r->error;
        }
    }
    return 0;
}
#if !CC35_OTA_LITE
int asset_http_begin(asset_http_cursor_t *c, void *data, uint32_t capacity, uint32_t size)
{
    memset(c, 0, sizeof(*c));
    if (!data || size < ASSET_HEADER_SIZE || size > capacity) { return -1; }
    c->data = data; c->size = size; return 0;
}
int asset_http_write(asset_http_cursor_t *c, const void *data, size_t size)
{
    if (!c->data || !data || c->received > c->size || size > c->size - c->received) { return -1; }
    if (!size) { return 0; }
    uint32_t end = c->received + (uint32_t)size;
    memcpy(c->data + c->received, data, size);
    /* Check the bytes just stored while they are still hot in the cache. */
    uint32_t start = c->now_us ? c->now_us() : 0;
    asset_pack_crc_feed(&c->crcs, c->data, c->received, end);
    if (c->now_us) { c->crc_us += c->now_us() - start; }
    c->received = end;
    return 0;
}
asset_error_t asset_http_finish(asset_http_cursor_t *c, asset_pack_t *pack)
{
    if (!c->data || c->received != c->size) {
        memset(pack, 0, sizeof(*pack));
        return ASSET_ERR_BOUNDS;
    }
    /* The ordinary validator owns error precedence for malformed layouts.
     * A later recheck cannot assume the backing store is still unchanged. */
    const asset_pack_crcs_t *crcs = !c->finished && c->crcs.count && c->crcs.next == c->size &&
                                    !c->crcs.remaining ? &c->crcs : NULL;
    c->finished = 1;
    return asset_pack_open_with_crcs(pack, c->data, c->size, crcs);
}
#endif
