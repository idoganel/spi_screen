#include "siv_install.h"

#include <string.h>

static const char *siv_install_pass(const siv_container *c, const siv_backend *b, const uint8_t *key,
                                   uint8_t *buf, size_t cap, uint8_t *manifest,
                                   const siv_fwu *fwu, int write)
{
    siv_ctx ctx = {0};
    const char *reason = "crypto";
    if (siv_decrypt_begin(&ctx, b, key, c->ad, c->ad_len, c->ad_count, c->tag, c->plaintext_len)) {
        goto done;
    }
    for (size_t offset = 0; offset < c->plaintext_len;) {
        size_t n = c->plaintext_len - offset;
        if (n > cap) {
            n = cap;
        }
        memcpy(buf, c->ciphertext + offset, n);
        if (siv_decrypt_update(&ctx, buf, buf, n)) {
            goto done;
        }
        if (fwu) {
            size_t skip = 0;
            if (offset < fwu->manifest_len) {
                skip = fwu->manifest_len - offset;
                if (skip > n) {
                    skip = n;
                }
                if (!write) {
                    memcpy(manifest + offset, buf, skip);
                } else if (memcmp(manifest + offset, buf, skip)) {
                    reason = "manifest_changed";
                    goto done;
                }
            }
            if (write && skip < n && fwu->write(fwu->state, offset + skip, buf + skip, n - skip)) {
                reason = "write";
                goto done;
            }
        }
        siv_wipe(buf, n);
        offset += n;
    }
    size_t out_len;
    int rc = siv_decrypt_final(&ctx, NULL, &out_len);
    reason = rc == SIV_OK ? NULL : (rc == SIV_AUTH ? "tag" : "crypto");
done:
    siv_abort(&ctx);
    siv_wipe(buf, cap);
    return reason;
}

const char *siv_install(const siv_container *c, const siv_backend *b, const uint8_t key[SIV_KEY],
                        uint8_t *scratch, size_t capacity, uint8_t *manifest, const siv_fwu *fwu)
{
    if (!capacity || (fwu && (!manifest || c->plaintext_len < fwu->manifest_len))) {
        return "manifest_size";
    }
    const char *reason = siv_install_pass(c, b, key, scratch, capacity, manifest, fwu, 0);
    if (!fwu) {
        return reason;
    }
    if (!reason) {
        reason = fwu->validate(fwu->state, c, manifest);
    }
    if (!reason) {
        reason = fwu->start(fwu->state, manifest, fwu->manifest_len) ? "start" :
                 siv_install_pass(c, b, key, scratch, capacity, manifest, fwu, 1);
        if (!reason && fwu->finish(fwu->state)) {
            reason = "finish";
        }
        if (!reason && fwu->install(fwu->state)) {
            reason = "install";
        }
        if (reason) {
            int cancel = fwu->cancel(fwu->state);
            int clean = fwu->clean(fwu->state);
            if (cancel || clean) {
                reason = "cleanup";
            }
        }
    }
    siv_wipe(manifest, fwu->manifest_len);
    return reason;
}
