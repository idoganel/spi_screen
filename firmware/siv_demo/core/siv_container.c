#include "siv_container.h"

#include <string.h>

/* PUBLIC DEMO KEY, NOT SECRET. RFC 5297 A.1. */
const uint8_t siv_demo_key[SIV_KEY] = {
    0xff, 0xfe, 0xfd, 0xfc, 0xfb, 0xfa, 0xf9, 0xf8, 0xf7, 0xf6, 0xf5, 0xf4, 0xf3, 0xf2, 0xf1, 0xf0,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff
};

static const uint8_t siv_container_product[16] = SIV_PRODUCT;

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

static int siv_container_valid_chunk(uint32_t len)
{
    return len == 4096 || len == 8192 || len == SIV_CHUNK_MAX;
}

int siv_container_parse(siv_container *out, const uint8_t *header, size_t len, uint64_t file_len)
{
    if (!out || !header || len != SIV_HEADER_BYTES || memcmp(header, "SIV2", 4) ||
        siv_container_get32(header + 4) != SIV_HEADER_BYTES || siv_container_get32(header + 28) ||
        memcmp(header + 48, siv_container_product, sizeof(siv_container_product))) {
        return SIV_ERROR;
    }
    uint32_t size = siv_container_get32(header + 8);
    uint32_t chunk = siv_container_get32(header + 12);
    uint32_t count = siv_container_get32(header + 16);
    if (!size || !siv_container_valid_chunk(chunk) || count != 1 + (size - 1) / chunk ||
        file_len != SIV_HEADER_BYTES + (uint64_t)SIV_BLOCK * count + size) {
        return SIV_ERROR;
    }
    *out = (siv_container){size, chunk, count,
                          {header[20], header[21], (uint16_t)(header[22] | header[23] << 8),
                           siv_container_get32(header + 24)}};
    return SIV_OK;
}

int siv_container_header(uint8_t out[SIV_HEADER_BYTES], uint32_t plaintext_len, uint32_t chunk_len,
                         siv_version version, const uint8_t file_id[SIV_BLOCK])
{
    if (!out || !file_id || !plaintext_len || !siv_container_valid_chunk(chunk_len)) {
        return SIV_ERROR;
    }
    memcpy(out, "SIV2", 4);
    siv_container_put32(out + 4, SIV_HEADER_BYTES);
    siv_container_put32(out + 8, plaintext_len);
    siv_container_put32(out + 12, chunk_len);
    siv_container_put32(out + 16, 1 + (plaintext_len - 1) / chunk_len);
    out[20] = version.major;
    out[21] = version.minor;
    out[22] = (uint8_t)version.revision;
    out[23] = (uint8_t)(version.revision >> 8);
    siv_container_put32(out + 24, version.build);
    siv_container_put32(out + 28, 0);
    memcpy(out + 32, file_id, SIV_BLOCK);
    memcpy(out + 48, siv_container_product, sizeof(siv_container_product));
    return SIV_OK;
}

size_t siv_container_chunk(const siv_container *c, uint32_t index)
{
    if (index >= c->count) {
        return 0;
    }
    uint32_t remaining = c->plaintext_len - index * c->chunk_len;
    return remaining < c->chunk_len ? remaining : c->chunk_len;
}

void siv_container_ad(uint8_t out[8], uint32_t index, uint32_t count)
{
    siv_container_put32(out, index);
    siv_container_put32(out + 4, index == count - 1);
}

int siv_container_version_cmp(siv_version a, siv_version b)
{
    if (a.major != b.major) { return a.major < b.major ? -1 : 1; }
    if (a.minor != b.minor) { return a.minor < b.minor ? -1 : 1; }
    if (a.revision != b.revision) { return a.revision < b.revision ? -1 : 1; }
    return (a.build > b.build) - (a.build < b.build);
}
