#include "siv_ota.h"

#include <string.h>

#if CC35_OTA_INSTALL
const char *siv_ota_route_guard(siv_ota_route route, siv_ota_state state)
{
    if (route == OTA_ROUTE_STATUS) { return NULL; }
    if (state == OTA_TRANSFER) { return "busy"; }
    if (route == OTA_ROUTE_REBOOT) {
        return state == OTA_STAGED || state == OTA_PENDING ? NULL : "no_reboot_pending";
    }
    if (state == OTA_STAGED || state == OTA_PENDING) { return "reboot_pending"; }
    /* In a trial the inactive slot holds the image a rollback returns to: never erase it. */
    if ((route == OTA_ROUTE_INSTALL || route == OTA_ROUTE_ERASE) && state == OTA_TRIAL) { return "trial"; }
    if (route == OTA_ROUTE_ACCEPT || route == OTA_ROUTE_REJECT) {
        return state == OTA_TRIAL ? NULL : "no_trial";
    }
    return NULL;
}
#endif

const char *siv_ota_verify_guard(int active, int pack_upload, int wifi_joined)
{
    if (active || pack_upload) { return "busy"; }
    return wifi_joined ? NULL : "wifi";
}

void siv_ota_begin(siv_ota_stream *s, uint32_t length)
{
    memset(s, 0, sizeof(*s));
    s->length = length;
}

const char *siv_ota_feed(siv_ota_stream *s, const siv_backend *backend,
                         const void *input, size_t size, uint32_t (*now_us)(void))
{
    if (s->error) {
        return s->error;
    }
    if (size > s->length - s->received) {
        return siv_ota_end(s, "size");
    }
    const uint8_t *p = input;
    while (size) {
        int header = s->received < SIV_HEADER_BYTES;
        size_t payload = siv_container_chunk(&s->update.container, s->update.next);
        size_t record = header ? SIV_HEADER_BYTES : SIV_BLOCK + payload;
        int tag = !header && s->used < SIV_BLOCK;
        size_t end = tag ? SIV_BLOCK : record;
        size_t n = size < end - s->used ? size : end - s->used;
        uint8_t *dst = header ? s->header + s->used :
                       tag ? s->tag + s->used : s->data + (s->used - SIV_BLOCK);
        memcpy(dst, p, n);
        s->used += n;
        s->received += (uint32_t)n;
        p += n;
        size -= n;
        if (s->used != record) {
            continue;
        }
        s->used = 0;
        if (header) {
            if (!memcmp(s->header, "SIV2", 4) && siv_container_get32(s->header + 12) != SIV_OTA_CHUNK) {
                return siv_ota_end(s, "chunk");
            }
            if (siv_container_get32(s->header + 8) > SIV_OTA_IMAGE_MAX) {
                return siv_ota_end(s, "size");
            }
            const siv_fwu *fwu = NULL;
#if CC35_OTA_INSTALL
            fwu = s->fwu;
#endif
            const char *reason = siv_update_begin(&s->update, s->header, sizeof(s->header), s->length,
                                                   backend, siv_demo_key, s->data, sizeof(s->data), fwu);
            if (reason) {
                return siv_ota_end(s, reason);
            }
        } else {
#if CC35_BENCH_TRACE && !CC35_OTA_LITE
            if (s->observe_chunk) { s->observe_chunk(0, (uint32_t)payload); }
#endif
            uint32_t start = now_us();
            const char *reason = siv_update_chunk(&s->update, s->update.next, s->tag, s->data, payload);
            uint32_t elapsed = now_us() - start;
            s->crypto_us += elapsed;
#if CC35_BENCH_TRACE && !CC35_OTA_LITE
            if (s->observe_chunk) { s->observe_chunk(1, elapsed); }
#endif
#if !CC35_OTA_LITE
            s->stalls += elapsed > SIV_OTA_STALL_US;
#endif
            if (elapsed > s->slowest_us) {
                s->slowest_us = elapsed;
            }
            if (reason) {
                return siv_ota_end(s, reason);
            }
            s->bytes += (uint32_t)payload;
        }
    }
    return NULL;
}

const char *siv_ota_end(siv_ota_stream *s, const char *reason)
{
    if (s->error) {
        return s->error;
    }
    if (!reason && s->received != s->length) {
        reason = "size";
    }
    s->error = reason ? siv_update_abort(&s->update, reason) : siv_update_finish(&s->update);
    siv_wipe(s->data, sizeof(s->data));
    siv_wipe(s->tag, sizeof(s->tag));
    siv_wipe(s->header, sizeof(s->header));
    siv_wipe(s->update.header, sizeof(s->update.header));
    return s->error;
}

void siv_ota_rate_init(siv_ota_rate *b, uint32_t rate, uint32_t now_us)
{
    *b = (siv_ota_rate){rate, now_us, SIV_OTA_BURST * 1000u};
}

uint32_t siv_ota_wait_us(siv_ota_rate *b, size_t bytes, uint32_t now_us)
{
    if (!b->rate) {
        return 0;
    }
    /* Credit is in thousandths of a byte, so 1 KB/s adds one unit per us. */
    uint64_t added = (uint64_t)(now_us - b->last_us) * b->rate;
    /* Retain credit earned while sleeping through an RTOS tick boundary. */
    uint32_t space = 4u * SIV_OTA_BURST * 1000u - b->credit;
    b->credit += added < space ? (uint32_t)added : space;
    b->last_us = now_us;
    uint32_t need = (uint32_t)bytes * 1000u;
    return need > b->credit ? 1 + (need - b->credit - 1) / b->rate : 0;
}

void siv_ota_charge(siv_ota_rate *b, size_t bytes)
{
    if (b->rate) {
        b->credit -= (uint32_t)bytes * 1000u;
    }
}

int siv_ota_parse_rate(const char *text, uint32_t *rate)
{
    uint32_t value = 0;
    if (!*text) {
        return 0;
    }
    for (; *text; ++text) {
        unsigned digit = (unsigned char)*text - '0';
        if (digit > 9 || value > (UINT32_MAX - digit) / 10u) {
            return 0;
        }
        value = value * 10u + digit;
    }
    *rate = value;
    return 1;
}
