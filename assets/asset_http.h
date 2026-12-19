#ifndef ASSET_HTTP_H
#define ASSET_HTTP_H
#include "asset_pack.h"
#include "play_stop.h"
/* Install routes: lite image, and the 16 MB product (O1c). See common/ota/siv_ota.h. */
#ifndef CC35_OTA_INSTALL
#define CC35_OTA_INSTALL CC35_OTA_LITE
#endif
#if CC35_OTA_LITE
#define ASSET_HTTP_HEADERS 1460U
#else
#define ASSET_HTTP_HEADERS 2048U
#endif
typedef enum {
    ASSET_HTTP_PACK = 1, ASSET_HTTP_STATUS, ASSET_HTTP_PLAY, ASSET_HTTP_SAVE,
#if CC35_PLAY_STOP
    ASSET_HTTP_STOP,
#endif
#if CC35_SIV_OTA
    ASSET_HTTP_OTA_VERIFY,
#if CC35_OTA_INSTALL
    ASSET_HTTP_OTA_INSTALL, ASSET_HTTP_OTA_STATUS, ASSET_HTTP_OTA_ACCEPT,
    ASSET_HTTP_OTA_REJECT, ASSET_HTTP_OTA_REBOOT,
#if !CC35_OTA_LITE
    /* The lite image's request switch maps every other control route to reboot, so it never parses this one. */
    ASSET_HTTP_OTA_ERASE,
#endif
#endif
#endif
} asset_http_route_t;
typedef struct {
    char header[ASSET_HTTP_HEADERS];
    size_t used;
    uint32_t length, loops;
    char id[32];
    asset_http_route_t route;
    int ready, error;
#if CC35_SIV_OTA
    uint32_t rate;
    int has_rate;
#endif
} asset_http_t;
void asset_http_init(asset_http_t *request);
/* Stops precisely after headers. Errors are HTTP status codes, never input text. */
int asset_http_headers(asset_http_t *request, const void *data, size_t size,
                       size_t *consumed, uint32_t capacity);
typedef struct {
    uint8_t *data;
    uint32_t size, received;
    asset_pack_crcs_t crcs;
    uint32_t (*now_us)(void); /* Optional elapsed-time source, set after begin. */
    uint32_t crc_us;
    int finished;
} asset_http_cursor_t;
/* The writer exclusively owns data through the first finish. */
int asset_http_begin(asset_http_cursor_t *cursor, void *data, uint32_t capacity, uint32_t size);
int asset_http_write(asset_http_cursor_t *cursor, const void *data, size_t size);
asset_error_t asset_http_finish(asset_http_cursor_t *cursor, asset_pack_t *pack);
#endif
