#ifndef SIV_LINK_H
#define SIV_LINK_H

#include "siv_container.h"

#define SIV_FRAME_PREFIX 8u
#define SIV_FRAME_PAYLOAD 1024u
#define SIV_FRAME_BYTES (SIV_FRAME_PREFIX + SIV_FRAME_PAYLOAD + 4u)

enum { SIV_LINK_NEW, SIV_LINK_RETRY, SIV_LINK_SEQUENCE, SIV_LINK_DUPLICATE };

typedef struct {
    uint32_t next, last_crc;
} siv_link;

uint32_t siv_link_crc(const uint8_t *data, size_t len);
int siv_link_check(const siv_link *link, const uint8_t frame[SIV_FRAME_BYTES], size_t expected);
void siv_link_acknowledge(siv_link *link, const uint8_t frame[SIV_FRAME_BYTES]);

#endif
