#ifndef SIV_OTA_H
#define SIV_OTA_H

#include "siv_update.h"

#define SIV_OTA_CHUNK 4096u
#define SIV_OTA_BURST 1460u
#define SIV_OTA_IMAGE_MAX (0x1bb000u - 8192u)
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
} siv_ota_stream;

void siv_ota_begin(siv_ota_stream *stream, uint32_t length);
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
