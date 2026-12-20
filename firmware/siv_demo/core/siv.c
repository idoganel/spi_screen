#include "siv.h"

#include <string.h>

enum { SIV_ACTIVE = 1, SIV_CLOSED = 2 };

void siv_wipe(void *data, size_t len)
{
    volatile uint8_t *p = data;
    while (len--) {
        *p++ = 0;
    }
}

static void siv_close(siv_ctx *ctx)
{
    if (ctx->backend) {
        ctx->backend->ops->abort(ctx->backend->state);
    }
    siv_wipe(ctx, sizeof(*ctx));
    ctx->state = SIV_CLOSED;
}

void siv_abort(siv_ctx *ctx)
{
    if (ctx) {
        siv_close(ctx);
    }
}

static void siv_double(uint8_t block[SIV_BLOCK])
{
    unsigned carry = block[0] >> 7;
    for (size_t i = 0; i < SIV_BLOCK - 1; ++i) {
        block[i] = (uint8_t)((block[i] << 1) | (block[i + 1] >> 7));
    }
    block[SIV_BLOCK - 1] = (uint8_t)((block[SIV_BLOCK - 1] << 1) ^ (0x87u & (0u - carry)));
}

static int siv_mac(const siv_backend *b, const uint8_t *key, const uint8_t *in, size_t n, uint8_t *tag)
{
    if (b->ops->cmac_start(b->state, key)) {
        return SIV_ERROR;
    }
    if (n >= 2 * SIV_BLOCK) {
        size_t prefix = (n - SIV_BLOCK) & ~(size_t)(SIV_BLOCK - 1);
        if (b->ops->cmac_update(b->state, in, prefix)) {
            return SIV_ERROR;
        }
        in += prefix;
        n -= prefix;
    }
    return b->ops->cmac_final(b->state, in, n, tag);
}

static int siv_begin(siv_ctx *ctx, const siv_backend *b, const uint8_t *key,
                     const uint8_t *const ad[], const size_t lens[], size_t count,
                     uint8_t *prefix, int reuse)
{
    uint8_t zero[SIV_BLOCK] = {0};
    uint8_t mac[SIV_BLOCK];
    int status = SIV_ERROR;
    if (!b || !b->ops || !b->ops->abort || !b->ops->cmac_start || !b->ops->cmac_update ||
        !b->ops->cmac_final || !b->ops->ctr_start || !b->ops->ctr_update || !b->ops->ctr_final ||
        !key || count > SIV_MAX_AD || (count && (!ad || !lens))) {
        return status;
    }
    ctx->backend = b;
    if (reuse) {
        memcpy(ctx->d, prefix, SIV_BLOCK);
    } else if (siv_mac(b, key, zero, sizeof(zero), ctx->d)) {
        return status;
    }
    for (size_t i = reuse ? 1 : 0; i < count; ++i) {
        if ((lens[i] && !ad[i]) || siv_mac(b, key, ad[i], lens[i], mac)) {
            goto done;
        }
        siv_double(ctx->d);
        for (size_t j = 0; j < SIV_BLOCK; ++j) {
            ctx->d[j] ^= mac[j];
        }
        if (prefix && i == 0) { memcpy(prefix, ctx->d, SIV_BLOCK); }
    }
    status = b->ops->cmac_start(b->state, key);
done:
    siv_wipe(mac, sizeof(mac));
    return status;
}

static int siv_feed(siv_ctx *ctx, const uint8_t *in, size_t len)
{
    const siv_backend *b = ctx->backend;
    /* A complete aligned record needs just one update before xorend. */
    if (!ctx->tail_len && len == ctx->remaining && len >= 2 * SIV_BLOCK &&
        len % SIV_BLOCK == 0 && !((uintptr_t)in & 3u)) {
        if (b->ops->cmac_update(b->state, in, len - SIV_BLOCK)) { return SIV_ERROR; }
        memcpy(ctx->tail, in + len - SIV_BLOCK, SIV_BLOCK);
        ctx->tail_len = SIV_BLOCK;
        return SIV_OK;
    }
    /* Send only complete prefix blocks. Preserve the last 16..31 bytes so
     * xorend can straddle the final CMAC block without revisiting input. */
    if (len >= sizeof(ctx->tail) - ctx->tail_len) {
        size_t first = sizeof(ctx->tail) - ctx->tail_len;
        memcpy(ctx->tail + ctx->tail_len, in, first);
        if (b->ops->cmac_update(b->state, ctx->tail, SIV_BLOCK)) {
            return SIV_ERROR;
        }
        memmove(ctx->tail, ctx->tail + SIV_BLOCK, SIV_BLOCK);
        ctx->tail_len = SIV_BLOCK;
        in += first;
        len -= first;
        if (len >= SIV_BLOCK) {
            /* The saved block precedes the new input, even when the new
             * input ends in a partial block. */
            size_t prefix = (len - SIV_BLOCK) & ~(size_t)(SIV_BLOCK - 1);
            if (b->ops->cmac_update(b->state, ctx->tail, SIV_BLOCK) ||
                (prefix && b->ops->cmac_update(b->state, in, prefix))) {
                return SIV_ERROR;
            }
            ctx->tail_len = 0;
            in += prefix;
            len -= prefix;
        }
    }
    if (len) {
        memcpy(ctx->tail + ctx->tail_len, in, len);
        ctx->tail_len += len;
    }
    return SIV_OK;
}

static int siv_tag(siv_ctx *ctx, uint8_t tag[SIV_BLOCK])
{
    if (ctx->tail_len < SIV_BLOCK) {
        ctx->tail[ctx->tail_len++] = 0x80;
        memset(ctx->tail + ctx->tail_len, 0, SIV_BLOCK - ctx->tail_len);
        ctx->tail_len = SIV_BLOCK;
        siv_double(ctx->d);
    }
    for (size_t i = 0; i < SIV_BLOCK; ++i) {
        ctx->tail[ctx->tail_len - SIV_BLOCK + i] ^= ctx->d[i];
    }
    return ctx->backend->ops->cmac_final(ctx->backend->state, ctx->tail, ctx->tail_len, tag);
}

static int siv_counter(const siv_backend *b, const uint8_t *key, const uint8_t *tag)
{
    uint8_t iv[SIV_BLOCK];
    memcpy(iv, tag, sizeof(iv));
    iv[8] &= 0x7f;
    iv[12] &= 0x7f;
    int status = b->ops->ctr_start(b->state, key + SIV_BLOCK, iv);
    siv_wipe(iv, sizeof(iv));
    return status;
}

static int siv_decrypt_start(siv_ctx *ctx, const siv_backend *b, const uint8_t key[SIV_KEY],
                             const uint8_t *const ad[], const size_t lens[], size_t count,
                             const uint8_t tag[SIV_BLOCK], size_t total_len, uint8_t *prefix, int reuse)
{
    if (!ctx) {
        return SIV_ERROR;
    }
    if (ctx->state || !tag || (reuse && !prefix) ||
        siv_begin(ctx, b, key, ad, lens, count, prefix, reuse) || siv_counter(b, key, tag)) {
        siv_close(ctx);
        return SIV_ERROR;
    }
    memcpy(ctx->tag, tag, SIV_BLOCK);
    ctx->remaining = total_len;
    ctx->state = SIV_ACTIVE;
    return SIV_OK;
}

int siv_decrypt_begin(siv_ctx *ctx, const siv_backend *b, const uint8_t key[SIV_KEY],
                      const uint8_t *const ad[], const size_t lens[], size_t count,
                      const uint8_t tag[SIV_BLOCK], size_t total_len)
{
    return siv_decrypt_start(ctx, b, key, ad, lens, count, tag, total_len, NULL, 0);
}

int siv_decrypt_begin_record(siv_ctx *ctx, const siv_backend *b, const uint8_t key[SIV_KEY],
                             const uint8_t *const ad[2], const size_t lens[2],
                             const uint8_t tag[SIV_BLOCK], size_t total_len,
                             uint8_t prefix[SIV_BLOCK], int reuse)
{
    return siv_decrypt_start(ctx, b, key, ad, lens, 2, tag, total_len, prefix, reuse);
}

int siv_decrypt_update(siv_ctx *ctx, const uint8_t *in, uint8_t *out, size_t len)
{
    if (!ctx) {
        return SIV_ERROR;
    }
    if (ctx->state != SIV_ACTIVE || len > ctx->remaining || (len && (!in || !out))) {
        siv_close(ctx);
        return SIV_ERROR;
    }
    const siv_backend *b = ctx->backend;
    if (len && (b->ops->ctr_update(b->state, in, out, len) || siv_feed(ctx, out, len))) {
        siv_wipe(out, len);
        siv_close(ctx);
        return SIV_ERROR;
    }
    ctx->remaining -= len;
    return SIV_OK;
}

int siv_decrypt_final(siv_ctx *ctx, uint8_t *out, size_t *out_len)
{
    uint8_t tag[SIV_BLOCK];
    unsigned different = 0;
    int status = SIV_ERROR;
    (void)out;
    if (out_len) {
        *out_len = 0;
    }
    if (!ctx) {
        return status;
    }
    if (out_len && ctx->state == SIV_ACTIVE && !ctx->remaining &&
        !ctx->backend->ops->ctr_final(ctx->backend->state) && !siv_tag(ctx, tag)) {
        for (size_t i = 0; i < SIV_BLOCK; ++i) {
            different |= (unsigned)(tag[i] ^ ctx->tag[i]);
        }
        status = different ? SIV_AUTH : SIV_OK;
    }
    siv_wipe(tag, sizeof(tag));
    siv_close(ctx);
    return status;
}

int siv_encrypt(const siv_backend *b, const uint8_t key[SIV_KEY],
                const uint8_t *const ad[], const size_t lens[], size_t count,
                const uint8_t *in, uint8_t *out, size_t len, uint8_t tag[SIV_BLOCK])
{
    siv_ctx ctx = {0};
    int status = SIV_ERROR;
    if (tag && (!len || (in && out)) && !siv_begin(&ctx, b, key, ad, lens, count, NULL, 0) &&
        !siv_feed(&ctx, in, len) && !siv_tag(&ctx, tag) && !siv_counter(b, key, tag) &&
        (!len || !b->ops->ctr_update(b->state, in, out, len)) && !b->ops->ctr_final(b->state)) {
        status = SIV_OK;
    }
    if (status) {
        if (tag) {
            siv_wipe(tag, SIV_BLOCK);
        }
        if (out) {
            siv_wipe(out, len);
        }
    }
    siv_close(&ctx);
    return status;
}
