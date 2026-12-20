#include "siv_update.h"

#include <string.h>

static const char *siv_update_fail(siv_update *u, const char *reason)
{
    if (u->error) {
        return u->error;
    }
    siv_wipe(u->header, sizeof(u->header));
    if (u->buffer) {
        siv_wipe(u->buffer, u->capacity);
    }
    if (u->started) {
        int cancel = u->fwu->cancel(u->fwu->state);
        int clean = u->fwu->clean(u->fwu->state);
        if (cancel || clean) {
            reason = "cleanup";
        }
    }
    u->started = 0;
    u->active = 0;
    return u->error = reason;
}

const char *siv_update_begin(siv_update *u, const uint8_t *header, size_t header_len, uint64_t file_len,
                             const siv_backend *backend, const uint8_t key[SIV_KEY],
                             uint8_t *buffer, size_t capacity, const siv_fwu *fwu)
{
    if (u->active) {
        return siv_update_fail(u, "order");
    }
    *u = (siv_update){.backend = backend, .key = key, .fwu = fwu, .buffer = buffer, .capacity = capacity};
    if (siv_container_parse(&u->container, header, header_len, file_len)) {
        return siv_update_fail(u, "container");
    }
    if (!buffer || capacity < u->container.chunk_len) {
        return siv_update_fail(u, "buffer");
    }
    if (fwu) {
        if (!fwu->manifest_len || fwu->manifest_len > siv_container_chunk(&u->container, 0)) {
            return siv_update_fail(u, "manifest_size");
        }
        const char *reason = fwu->preflight(fwu->state, &u->container);
        if (reason) {
            return siv_update_fail(u, reason);
        }
    }
    memcpy(u->header, header, sizeof(u->header));
    u->active = 1;
    return NULL;
}

static int siv_update_decrypt(const siv_backend *backend, const uint8_t *key, const uint8_t *header,
                              uint8_t *prefix, uint32_t index, uint32_t count, const uint8_t *tag,
                              const uint8_t *cipher, uint8_t *plain, size_t len)
{
    uint8_t position[8];
    siv_container_ad(position, index, count);
    const uint8_t *ad[] = {header, position};
    const size_t sizes[] = {SIV_HEADER_BYTES, sizeof(position)};
    siv_ctx ctx = {0};
    int rc = prefix ? siv_decrypt_begin_record(&ctx, backend, key, ad, sizes, tag, len, prefix, index != 0)
                    : siv_decrypt_begin(&ctx, backend, key, ad, sizes, 2, tag, len);
    if (!rc) {
        rc = siv_decrypt_update(&ctx, cipher, plain, len);
    }
    if (!rc) {
        size_t final;
        rc = siv_decrypt_final(&ctx, NULL, &final);
    }
    siv_abort(&ctx);
    if (rc) {
        siv_wipe(plain, len);
    }
    return rc;
}

int siv_update_open(const siv_backend *backend, const uint8_t key[SIV_KEY],
                    const uint8_t header[SIV_HEADER_BYTES], uint32_t index, uint32_t count,
                    const uint8_t tag[SIV_BLOCK], uint8_t *buffer, size_t len)
{
    return siv_update_decrypt(backend, key, header, NULL, index, count, tag, buffer, buffer, len);
}

static const char *siv_update_consume(siv_update *u, uint32_t index, const uint8_t *buffer, size_t len)
{
    const siv_fwu *fwu = u->fwu;
    if (fwu) {
        size_t skip = 0;
        if (index == 0) {
            const char *reason = fwu->validate(fwu->state, &u->container, buffer);
            if (reason) {
                return reason;
            }
            skip = fwu->manifest_len;
            /* A failing start may have erased or programmed part of the slot. */
            u->started = 1;
            if (fwu->start(fwu->state, buffer, skip)) {
                return "start";
            }
        }
        size_t offset = (size_t)index * u->container.chunk_len + skip;
        if (len > skip && fwu->write(fwu->state, offset, buffer + skip, len - skip)) {
            return "write";
        }
    }
    return NULL;
}

const char *siv_update_chunk(siv_update *u, uint32_t index, const uint8_t tag[SIV_BLOCK],
                             uint8_t *buffer, size_t len)
{
    size_t expected = siv_container_chunk(&u->container, index);
    if (!u->active || index != u->next || !expected || len != expected || buffer != u->buffer) {
        return siv_update_fail(u, "order");
    }
    const siv_backend *b = u->backend;
    uint8_t *plain = b && b->record && len <= b->record_size ? b->record : buffer;
    int rc = siv_update_decrypt(b, u->key, u->header, u->prefix, index, u->container.count,
                                tag, buffer, plain, len);
    if (rc) {
        return siv_update_fail(u, rc == SIV_AUTH ? "tag" : "crypto");
    }
    /* FWU borrows authenticated bytes synchronously. Erase them before
     * cancel/clean too, even if validation, start or write failed. */
    const char *reason = siv_update_consume(u, index, plain, len);
    siv_wipe(plain, len);
    if (reason) { return siv_update_fail(u, reason); }
    ++u->next;
    return NULL;
}

const char *siv_update_finish(siv_update *u)
{
    if (!u->active || u->next != u->container.count) {
        return siv_update_fail(u, "order");
    }
    siv_wipe(u->header, sizeof(u->header));
    if (u->fwu && u->fwu->finish(u->fwu->state)) {
        return siv_update_fail(u, "finish");
    }
    if (u->fwu && u->fwu->install(u->fwu->state)) {
        return siv_update_fail(u, "install");
    }
    u->active = 0;
    u->started = 0;
    return NULL;
}

const char *siv_update_abort(siv_update *u, const char *reason)
{
    return siv_update_fail(u, reason ? reason : "aborted");
}

const char *siv_update_accept_guard(int trial, int reboot_pending, uint8_t running_major, uint8_t primary_major)
{
    if (reboot_pending) {
        return "reboot_pending";
    }
    if (!trial) {
        return "no_trial";
    }
    return running_major == primary_major ? NULL : "otp_major";
}
