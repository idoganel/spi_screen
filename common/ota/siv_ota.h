#ifndef SIV_OTA_H
#define SIV_OTA_H

#include "siv_update.h"

/* The image can install an update (FWU path): the lite image and, since O1c, the 16 MB product.
 * The firmware makefile defines it; host tests that only know CC35_OTA_LITE get the lite value. */
#ifndef CC35_OTA_INSTALL
#define CC35_OTA_INSTALL CC35_OTA_LITE
#endif

#define SIV_OTA_CHUNK 4096u
#define SIV_OTA_BURST 1460u
#define SIV_OTA_STALL_US 33333u
#ifdef CC35_OTA_SLOT_KB
/* 16 MB layout: the signed file may fill the whole vendor slot (app KB plus the two GPE sectors),
 * less the 4 KiB PSA prefix, plus the 20 header bytes PSA keeps out of the slot. */
#define SIV_OTA_IMAGE_MAX (CC35_OTA_SLOT_KB * 1024u + 8192u - 4096u + 20u)
#else
#define SIV_OTA_IMAGE_MAX (0x1bb000u - 8192u)
#endif
#define SIV_OTA_BODY_MAX (SIV_HEADER_BYTES + SIV_OTA_IMAGE_MAX + \
                          SIV_BLOCK * ((SIV_OTA_IMAGE_MAX + SIV_OTA_CHUNK - 1u) / SIV_OTA_CHUNK))

typedef struct {
    siv_update update;
    _Alignas(4) uint8_t data[SIV_OTA_CHUNK];
    _Alignas(4) uint8_t header[SIV_HEADER_BYTES], tag[SIV_BLOCK];
    uint32_t length, received, bytes, slowest_us;
    uint64_t crypto_us;
    size_t used;
    const char *error;
#if CC35_OTA_INSTALL
    const siv_fwu *fwu;
#endif
#if !CC35_OTA_LITE
    uint32_t stalls;
#if CC35_BENCH_TRACE
    /* Optional observer: start at a complete input chunk (bytes), end after verification (us). */
    void (*observe_chunk)(int end, uint32_t value);
#endif
#endif
} siv_ota_stream;

void siv_ota_begin(siv_ota_stream *stream, uint32_t length);
#if CC35_OTA_INSTALL
#ifdef CC35_OTA_SLOT_KB
#define SIV_OTA_INSTALL_IMAGE_MAX SIV_OTA_IMAGE_MAX
#else
#define SIV_OTA_INSTALL_IMAGE_MAX (0x17c000u - 4096u + 20u)
#endif
#define SIV_OTA_INSTALL_BODY_MAX (SIV_HEADER_BYTES + SIV_OTA_INSTALL_IMAGE_MAX + \
    SIV_BLOCK * ((SIV_OTA_INSTALL_IMAGE_MAX + SIV_OTA_CHUNK - 1u) / SIV_OTA_CHUNK))

typedef enum {
    OTA_ROUTE_VERIFY, OTA_ROUTE_INSTALL, OTA_ROUTE_STATUS,
    OTA_ROUTE_ACCEPT, OTA_ROUTE_REJECT, OTA_ROUTE_REBOOT,
    /* Erase the inactive slot ahead of an install (16 MB product only). */
    OTA_ROUTE_ERASE
} siv_ota_route;
typedef enum {
    OTA_IDLE, OTA_TRANSFER, OTA_STAGED, OTA_PENDING, OTA_TRIAL
} siv_ota_state;

const char *siv_ota_route_guard(siv_ota_route route, siv_ota_state state);
#endif
/* The product verify route shares the HTTP/pack writer, while video only
 * reads pack data and has its own workspace. */
const char *siv_ota_verify_guard(int active, int pack_upload, int wifi_joined);
const char *siv_ota_feed(siv_ota_stream *stream, const siv_backend *backend,
                         const void *input, size_t size, uint32_t (*now_us)(void));
const char *siv_ota_end(siv_ota_stream *stream, const char *reason);

typedef struct {
    uint32_t rate, last_us, credit;
} siv_ota_rate;

void siv_ota_rate_init(siv_ota_rate *bucket, uint32_t rate, uint32_t now_us);
/* Ask for up to SIV_OTA_BURST bytes, then charge only the bytes actually read. */
uint32_t siv_ota_wait_us(siv_ota_rate *bucket, size_t bytes, uint32_t now_us);
void siv_ota_charge(siv_ota_rate *bucket, size_t bytes);
int siv_ota_parse_rate(const char *text, uint32_t *rate);

#endif
