#ifndef SIV_CONTAINER_H
#define SIV_CONTAINER_H

#include "siv.h"

#define SIV_HEADER_BYTES 64u
#define SIV_CHUNK_MAX 16384u
#define SIV_PRODUCT "cc35-siv-demo"

typedef struct {
    uint8_t major, minor;
    uint16_t revision;
    uint32_t build;
} siv_version;

typedef struct {
    uint32_t plaintext_len, chunk_len, count;
    siv_version version;
} siv_container;

extern const uint8_t siv_demo_key[SIV_KEY];

int siv_container_parse(siv_container *out, const uint8_t *header, size_t len, uint64_t file_len);
int siv_container_header(uint8_t out[SIV_HEADER_BYTES], uint32_t plaintext_len, uint32_t chunk_len,
                         siv_version version, const uint8_t file_id[SIV_BLOCK]);
size_t siv_container_chunk(const siv_container *c, uint32_t index);
void siv_container_ad(uint8_t out[8], uint32_t index, uint32_t count);
int siv_container_version_cmp(siv_version a, siv_version b);
uint32_t siv_container_get32(const uint8_t *p);
void siv_container_put32(uint8_t *p, uint32_t n);

#endif
