#ifndef SIV_CONTAINER_H
#define SIV_CONTAINER_H

#include "siv.h"

#define SIV_CONTAINER_MAX (2u * 1024u * 1024u)
#define SIV_HEADER_MAX 4096u
#define SIV_PRODUCT "cc35-siv-demo"

typedef struct {
    const uint8_t *ad[SIV_MAX_AD];
    size_t ad_len[SIV_MAX_AD];
    size_t ad_count;
    uint8_t tag[SIV_BLOCK];
    const uint8_t *ciphertext;
    size_t plaintext_len;
} siv_container;

extern const uint8_t siv_demo_key[SIV_KEY];
int siv_container_parse(siv_container *out, const uint8_t *data, size_t len);
/* Writes the canonical demo header for product and version AD. */
size_t siv_container_header(uint8_t *out, size_t cap, size_t plaintext_len, const char *version);
int siv_container_version(const siv_container *c, const char *version);
uint32_t siv_container_get32(const uint8_t *p);
void siv_container_put32(uint8_t *p, uint32_t n);

#endif
