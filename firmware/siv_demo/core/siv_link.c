#include "siv_link.h"

uint32_t siv_link_crc(const uint8_t *data, size_t len)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

int siv_link_check(const siv_link *link, const uint8_t frame[SIV_FRAME_BYTES], size_t expected)
{
    uint32_t crc = siv_container_get32(frame + SIV_FRAME_BYTES - 4);
    if (frame[0] != 'S' || frame[1] != 'V' || crc != siv_link_crc(frame, SIV_FRAME_BYTES - 4)) {
        return SIV_LINK_RETRY;
    }
    uint32_t seq = siv_container_get32(frame + 2);
    if (link->next && seq == link->next - 1 && crc == link->last_crc) {
        return SIV_LINK_DUPLICATE;
    }
    if (seq != link->next) {
        return SIV_LINK_SEQUENCE;
    }
    size_t len = (size_t)frame[6] | (size_t)frame[7] << 8;
    return len == expected ? SIV_LINK_NEW : SIV_LINK_RETRY;
}

void siv_link_acknowledge(siv_link *link, const uint8_t frame[SIV_FRAME_BYTES])
{
    link->last_crc = siv_container_get32(frame + SIV_FRAME_BYTES - 4);
    ++link->next;
}
