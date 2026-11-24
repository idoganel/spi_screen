#include "siv_container.h"

#include <string.h>

enum { SIV_FIXED_HEADER = 16 };

/* PUBLIC DEMO KEY, NOT SECRET. RFC 5297 A.1. */
const uint8_t siv_demo_key[SIV_KEY] = {
    0xff, 0xfe, 0xfd, 0xfc, 0xfb, 0xfa, 0xf9, 0xf8, 0xf7, 0xf6, 0xf5, 0xf4, 0xf3, 0xf2, 0xf1, 0xf0,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff
};

uint32_t siv_container_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void siv_container_put32(uint8_t *p, uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i) {
        p[i] = (uint8_t)(n >> (8 * i));
    }
}

int siv_container_parse(siv_container *out, const uint8_t *data, size_t len)
{
    if (!out) {
        return SIV_ERROR;
    }
    memset(out, 0, sizeof(*out));
    if (!data || len < SIV_FIXED_HEADER + SIV_BLOCK || len > SIV_CONTAINER_MAX ||
        memcmp(data, "SIV1", 4) || data[6] || data[7]) {
        return SIV_ERROR;
    }
    size_t header = (size_t)data[4] | (size_t)data[5] << 8;
    uint32_t count = siv_container_get32(data + 12);
    uint32_t plaintext = siv_container_get32(data + 8);
    if (header < SIV_FIXED_HEADER || header > SIV_HEADER_MAX || header > len - SIV_BLOCK ||
        plaintext != len - header - SIV_BLOCK || count >= SIV_MAX_AD ||
        count > (header - SIV_FIXED_HEADER) / 4) {
        return SIV_ERROR;
    }
    size_t offset = SIV_FIXED_HEADER + (size_t)count * 4;
    for (size_t i = 0; i < count; ++i) {
        uint32_t n = siv_container_get32(data + SIV_FIXED_HEADER + 4 * i);
        if (n > header - offset) {
            return SIV_ERROR;
        }
        out->ad[i + 1] = data + offset;
        out->ad_len[i + 1] = n;
        offset += n;
    }
    if (offset != header) {
        return SIV_ERROR;
    }
    out->ad[0] = data;
    out->ad_len[0] = header;
    out->ad_count = (size_t)count + 1;
    memcpy(out->tag, data + header, SIV_BLOCK);
    out->ciphertext = data + header + SIV_BLOCK;
    out->plaintext_len = plaintext;
    return SIV_OK;
}

size_t siv_container_header(uint8_t *out, size_t cap, size_t plaintext_len, const char *version)
{
    size_t vlen = strlen(version);
    const size_t product_len = sizeof(SIV_PRODUCT) - 1;
    const size_t fixed = SIV_FIXED_HEADER + 8 + product_len;
    if (vlen > SIV_HEADER_MAX - fixed) {
        return 0;
    }
    size_t header = fixed + vlen;
    if (!out || cap < header || plaintext_len > SIV_CONTAINER_MAX - header - SIV_BLOCK) {
        return 0;
    }
    memcpy(out, "SIV1", 4);
    siv_container_put32(out + 4, (uint32_t)header);
    siv_container_put32(out + 8, (uint32_t)plaintext_len);
    siv_container_put32(out + 12, 2);
    siv_container_put32(out + 16, (uint32_t)product_len);
    siv_container_put32(out + 20, (uint32_t)vlen);
    memcpy(out + 24, SIV_PRODUCT, product_len);
    memcpy(out + fixed, version, vlen);
    return header;
}

int siv_container_version(const siv_container *c, const char *version)
{
    size_t n = strlen(version);
    return c->ad_count == 3 && c->ad_len[1] == sizeof(SIV_PRODUCT) - 1 &&
           !memcmp(c->ad[1], SIV_PRODUCT, sizeof(SIV_PRODUCT) - 1) &&
           c->ad_len[2] == n && !memcmp(c->ad[2], version, n);
}
