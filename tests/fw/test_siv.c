#include "siv.h"
#include "siv_container.h"
#include "siv_link.h"
#include "siv_update.h"
#include "siv_soft.h"
#include "siv_vectors.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); exit(1); } } while (0)

typedef struct {
    siv_ctx ctx;
    siv_soft backend;
} test_siv_prefix;

static void test_siv_same_prefix(const test_siv_prefix *prefix, const siv_ctx *ctx, const siv_soft *state)
{
    const siv_ctx *ref = &prefix->ctx;
    const siv_soft *soft = &prefix->backend;
    CHECK(ctx->backend == ref->backend && ctx->state == ref->state && ctx->remaining == ref->remaining);
    CHECK(ctx->tail_len == ref->tail_len && !memcmp(ctx->tail, ref->tail, ctx->tail_len));
    CHECK(!memcmp(ctx->d, ref->d, sizeof(ctx->d)) && !memcmp(ctx->tag, ref->tag, sizeof(ctx->tag)));
    CHECK(state->used == soft->used && !memcmp(state->stream + state->used, soft->stream + soft->used, 16 - state->used));
    CHECK(!memcmp(state->counter, soft->counter, 16) && !memcmp(state->chain, soft->chain, 16));
    CHECK(!memcmp(state->mac_key, soft->mac_key, sizeof(state->mac_key)));
    CHECK(!memcmp(state->ctr_key, soft->ctr_key, sizeof(state->ctr_key)));
}

static void test_siv_splits(const siv_backend *b, const uint8_t *plain, const uint8_t *cipher,
                            const uint8_t *tag, size_t len)
{
    uint8_t out[80];
    const uint8_t *ad[] = {NULL};
    const size_t lens[] = {0};
    test_siv_prefix canonical[81];
    const siv_soft *soft = b->state;
    for (size_t n = 0; n <= len; ++n) {
        siv_ctx ctx = {0};
        CHECK(!siv_decrypt_begin(&ctx, b, siv_demo_key, ad, lens, 1, tag, len));
        CHECK(!siv_decrypt_update(&ctx, cipher, out, n));
        canonical[n].ctx = ctx;
        canonical[n].backend = *soft;
        siv_abort(&ctx);
    }
    /* Test every transition from a canonical prefix. Equal live state at
     * the next prefix makes the result independent of every earlier split. */
    for (size_t first = 0; first <= len; ++first) {
        for (size_t second = first; second <= len; ++second) {
            siv_ctx ctx = {0};
            CHECK(!siv_decrypt_begin(&ctx, b, siv_demo_key, ad, lens, 1, tag, len));
            CHECK(!siv_decrypt_update(&ctx, cipher, out, first));
            CHECK(!siv_decrypt_update(&ctx, cipher + first, out + first, second - first));
            test_siv_same_prefix(&canonical[second], &ctx, soft);
            CHECK(!siv_decrypt_update(&ctx, cipher + second, out + second, len - second));
            size_t final;
            CHECK(!siv_decrypt_final(&ctx, NULL, &final) && final == 0);
            CHECK(!memcmp(out, plain, len));
        }
    }
}

static void test_siv_core(const siv_backend *b)
{
    const char *failure = siv_vectors(b);
    if (failure) {
        fprintf(stderr, "KAT failure: %s\n", failure);
        exit(1);
    }
    uint8_t plain[4097], cipher[4097], out[4097], tag[16], other[16];
    const uint8_t *ad[SIV_MAX_AD + 1] = {0};
    size_t lens[SIV_MAX_AD + 1] = {0};
    for (size_t n = 0; n < sizeof(plain); ++n) {
        plain[n] = (uint8_t)(n ^ (n >> 7));
    }
    for (size_t n = 0; n <= 80; ++n) {
        CHECK(!siv_encrypt(b, siv_demo_key, ad, lens, 1, plain, cipher, n, tag));
        test_siv_splits(b, plain, cipher, tag, n);
    }
    CHECK(!siv_encrypt(b, siv_demo_key, NULL, NULL, 0, NULL, NULL, 0, tag));
    CHECK(!siv_encrypt(b, siv_demo_key, ad, lens, 1, NULL, NULL, 0, other));
    CHECK(memcmp(tag, other, sizeof(tag)));
    CHECK(!siv_encrypt(b, siv_demo_key, ad, lens, SIV_MAX_AD, NULL, NULL, 0, other));
    CHECK(siv_encrypt(b, siv_demo_key, ad, lens, SIV_MAX_AD + 1, NULL, NULL, 0, other) == SIV_ERROR);
    siv_ctx bad_ad = {0};
    CHECK(siv_decrypt_begin(&bad_ad, b, siv_demo_key, ad, lens, SIV_MAX_AD + 1, tag, 0) == SIV_ERROR);
    size_t final;
    CHECK(siv_decrypt_final(&bad_ad, NULL, &final) == SIV_ERROR);

    static const size_t sizes[] = {4095, 4096, 4097};
    static const size_t chunks[] = {1, 7, 15, 16, 17, 31, 32, 127, 1024, 4096};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        size_t n = sizes[i];
        CHECK(!siv_encrypt(b, siv_demo_key, NULL, NULL, 0, plain, cipher, n, tag));
        for (size_t j = 0; j < sizeof(chunks) / sizeof(chunks[0]); ++j) {
            siv_ctx ctx = {0};
            CHECK(!siv_decrypt_begin(&ctx, b, siv_demo_key, NULL, NULL, 0, tag, n));
            for (size_t pos = 0; pos < n;) {
                size_t len = n - pos < chunks[j] ? n - pos : chunks[j];
                CHECK(!siv_decrypt_update(&ctx, cipher + pos, out + pos, len));
                pos += len;
            }
            CHECK(!siv_decrypt_final(&ctx, NULL, &final) && !memcmp(out, plain, n));
        }
    }
    siv_ctx missing = {0};
    CHECK(!siv_decrypt_begin(&missing, b, siv_demo_key, NULL, NULL, 0, tag, 4));
    CHECK(siv_decrypt_final(&missing, NULL, &final) == SIV_ERROR);
    CHECK(siv_decrypt_update(&missing, cipher, out, 1) == SIV_ERROR);
    CHECK(siv_decrypt_begin(&missing, b, siv_demo_key, NULL, NULL, 0, tag, 0) == SIV_ERROR);
    siv_ctx extra = {0};
    CHECK(!siv_decrypt_begin(&extra, b, siv_demo_key, NULL, NULL, 0, tag, 1));
    CHECK(siv_decrypt_update(&extra, cipher, out, 2) == SIV_ERROR);
    CHECK(siv_decrypt_update(&extra, cipher, out, 1) == SIV_ERROR);
    CHECK(siv_decrypt_final(&extra, NULL, &final) == SIV_ERROR);
}

typedef struct {
    char calls[512];
    size_t used, offset, size;
    char fail;
} test_siv_fake;

static uint8_t test_siv_byte(size_t offset)
{
    return (uint8_t)(offset ^ (offset >> 8) ^ (offset >> 16));
}

static int test_siv_call(test_siv_fake *fake, char call)
{
    CHECK(fake->used < sizeof(fake->calls) - 1);
    fake->calls[fake->used++] = call;
    return fake->fail == call;
}

static const char *test_siv_preflight(void *state, const siv_container *c)
{
    test_siv_fake *fake = state;
    fake->size = c->plaintext_len;
    return test_siv_call(fake, 'p') ? "preflight" : NULL;
}

static const char *test_siv_validate(void *state, const siv_container *c, const uint8_t *p)
{
    CHECK(c->version.major == 1 && p[0] == test_siv_byte(0));
    return test_siv_call(state, 'v') ? "manifest" : NULL;
}

static int test_siv_write(void *state, size_t offset, const uint8_t *data, size_t n)
{
    test_siv_fake *fake = state;
    CHECK(offset == fake->offset && n && n <= fake->size - offset);
    for (size_t i = 0; i < n; ++i) {
        CHECK(data[i] == test_siv_byte(offset + i));
    }
    fake->offset += n;
    return test_siv_call(fake, offset == 0 ? 's' : 'w');
}

static int test_siv_start(void *state, const uint8_t *p, size_t n)
{
    CHECK(n == 8);
    return test_siv_write(state, 0, p, n);
}

static int test_siv_finish(void *state)
{
    test_siv_fake *fake = state;
    CHECK(fake->offset == fake->size);
    return test_siv_call(fake, 'f');
}

static int test_siv_install(void *state)
{
    return test_siv_call(state, 'i');
}

static int test_siv_cancel(void *state)
{
    return test_siv_call(state, 'x');
}

static int test_siv_clean(void *state)
{
    test_siv_fake *fake = state;
    CHECK(fake->calls[fake->used - 1] == 'x');
    return test_siv_call(state, 'c');
}

static siv_fwu test_siv_vtable(test_siv_fake *fake)
{
    return (siv_fwu){fake, 8, test_siv_preflight, test_siv_validate, test_siv_start, test_siv_write,
                     test_siv_finish, test_siv_install, test_siv_cancel, test_siv_clean};
}

static uint64_t test_siv_header(uint8_t header[SIV_HEADER_BYTES], uint32_t n, uint32_t chunk)
{
    uint8_t id[SIV_BLOCK] = {0xab, 0x35};
    CHECK(!siv_container_header(header, n, chunk, (siv_version){1, 1, 0, 0}, id));
    return SIV_HEADER_BYTES + (uint64_t)SIV_BLOCK * (1 + (n - 1) / chunk) + n;
}

static int test_siv_seal(const siv_backend *b, const uint8_t *header, uint32_t index, uint32_t count,
                         uint8_t *buf, size_t n, uint8_t tag[SIV_BLOCK])
{
    uint8_t pos[8];
    siv_container_ad(pos, index, count);
    const uint8_t *ad[] = {header, pos};
    const size_t lengths[] = {SIV_HEADER_BYTES, sizeof(pos)};
    return siv_encrypt(b, siv_demo_key, ad, lengths, 2, buf, buf, n, tag);
}

static const char *test_siv_feed(siv_update *u, const uint8_t *header, uint32_t index,
                                 uint32_t src, uint32_t ad_count, char flip)
{
    size_t n = siv_container_chunk(&u->container, index);
    uint8_t tag[SIV_BLOCK];
    for (size_t i = 0; i < n; ++i) {
        u->buffer[i] = test_siv_byte((size_t)src * u->container.chunk_len + i);
    }
    CHECK(!test_siv_seal(u->backend, header, src, ad_count, u->buffer, n, tag));
    if (flip == 'v') {
        tag[0] ^= 1;
    } else if (flip == 'c') {
        u->buffer[n - 1] ^= 1;
    }
    const char *reason = siv_update_chunk(u, index, tag, u->buffer, n);
    if (reason) { CHECK(!memcmp(u->prefix, (uint8_t[SIV_BLOCK]){0}, SIV_BLOCK)); }
    for (size_t i = 0; i < n; ++i) {
        CHECK(u->buffer[i] == 0);
    }
    return reason;
}

static void test_siv_latch(siv_update *u, const char *reason)
{
    uint8_t tag[SIV_BLOCK] = {0};
    CHECK(!memcmp(u->prefix, tag, SIV_BLOCK));
    CHECK(!strcmp(siv_update_chunk(u, 0, tag, u->buffer, 1), reason));
    CHECK(!strcmp(siv_update_finish(u), reason));
    CHECK(!strcmp(siv_update_abort(u, NULL), reason));
}

static void test_siv_parser(const siv_backend *b)
{
    uint8_t header[SIV_HEADER_BYTES], buf[4096];
    uint64_t total = test_siv_header(header, 73, sizeof(buf));
    siv_container parsed;
    for (uint64_t n = 0; n < total; ++n) {
        CHECK(siv_container_parse(&parsed, header, n < sizeof(header) ? (size_t)n : sizeof(header), n));
    }
    for (size_t i = 0; i < sizeof(header); ++i) {
        uint8_t changed[SIV_HEADER_BYTES];
        memcpy(changed, header, sizeof(changed));
        changed[i] ^= 1;
        for (unsigned install = 0; install < 2; ++install) {
            test_siv_fake fake = {0};
            siv_fwu fwu = test_siv_vtable(&fake);
            siv_update u = {0};
            const char *reason = siv_update_begin(&u, changed, sizeof(changed), total, b, siv_demo_key,
                                                  buf, sizeof(buf), install ? &fwu : NULL);
            int structurally_valid = (i >= 20 && i < 28) || (i >= 32 && i < 48);
            if (structurally_valid) {
                CHECK(!reason);
                CHECK(!strcmp(test_siv_feed(&u, header, 0, 0, 1, 0), "tag"));
            } else {
                CHECK(!strcmp(reason, "container"));
            }
            CHECK(!strcmp(fake.calls, install && structurally_valid ? "p" : ""));
        }
    }
    CHECK(siv_container_parse(&parsed, header, sizeof(header), total + 1));
    siv_container_put32(header + 16, 2);
    CHECK(siv_container_parse(&parsed, header, sizeof(header), total + SIV_BLOCK));
    for (uint32_t chunk = 4096; chunk <= SIV_CHUNK_MAX; chunk *= 2) {
        total = test_siv_header(header, UINT32_MAX, chunk);
        CHECK(total > UINT32_MAX && !siv_container_parse(&parsed, header, sizeof(header), total));
        CHECK(siv_container_chunk(&parsed, parsed.count - 1) == chunk - 1);
        CHECK(siv_container_parse(&parsed, header, sizeof(header), (uint32_t)total));
        siv_container_put32(header + 16, UINT32_MAX);
        CHECK(siv_container_parse(&parsed, header, sizeof(header), total));
    }
}

static void test_siv_good(const siv_backend *b, uint32_t size, uint32_t chunk, const char *calls)
{
    uint8_t header[SIV_HEADER_BYTES], buffer[SIV_CHUNK_MAX];
    uint64_t total = test_siv_header(header, size, chunk);
    test_siv_fake fake = {0};
    siv_fwu fwu = test_siv_vtable(&fake);
    siv_update u = {0};
    CHECK(!siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buffer, sizeof(buffer), &fwu));
    for (uint32_t i = 0; i < u.container.count; ++i) {
        CHECK(!test_siv_feed(&u, header, i, i, u.container.count, 0));
    }
    CHECK(!siv_update_finish(&u));
    CHECK(!memcmp(u.prefix, (uint8_t[SIV_BLOCK]){0}, SIV_BLOCK));
    if (calls) {
        CHECK(!strcmp(fake.calls, calls));
        fake = (test_siv_fake){0};
        CHECK(!siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buffer, sizeof(buffer), NULL));
        for (uint32_t i = 0; i < u.container.count; ++i) {
            CHECK(!test_siv_feed(&u, header, i, i, u.container.count, 0));
        }
        CHECK(!siv_update_finish(&u) && !fake.used);
    } else {
        CHECK(fake.used == u.container.count + 5 && !memcmp(fake.calls, "pvs", 3) &&
              !strcmp(fake.calls + fake.used - 2, "fi"));
        for (size_t i = 3; i < fake.used - 2; ++i) {
            CHECK(fake.calls[i] == 'w');
        }
    }
}

static void test_siv_errors(const siv_backend *b)
{
    static const struct { char fail; const char *calls, *reason; } cases[] = {
        {'p', "p", "preflight"}, {'v', "pv", "manifest"}, {'s', "pvsxc", "start"},
        {'w', "pvswxc", "write"}, {'f', "pvswwfxc", "finish"}, {'i', "pvswwfixc", "install"},
        {'x', "pvswxc", "cleanup"}, {'c', "pvswxc", "cleanup"}
    };
    uint8_t header[SIV_HEADER_BYTES], buf[4096];
    uint64_t total = test_siv_header(header, 4097, sizeof(buf));
    siv_update u = {0};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        test_siv_fake fake = {.fail = cases[i].fail};
        siv_fwu fwu = test_siv_vtable(&fake);
        const char *reason = siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key,
                                              buf, sizeof(buf), &fwu);
        if (!reason) { reason = test_siv_feed(&u, header, 0, 0, 2, 0); }
        if (!reason) {
            char flip = fake.fail == 'x' || fake.fail == 'c' ? 'c' : 0;
            reason = test_siv_feed(&u, header, 1, 1, 2, flip);
        }
        if (!reason) { reason = siv_update_finish(&u); }
        CHECK(reason && !strcmp(reason, cases[i].reason));
        test_siv_latch(&u, reason);
        CHECK(!strcmp(fake.calls, cases[i].calls));
    }
    test_siv_fake fake = {0};
    siv_fwu fwu = test_siv_vtable(&fake);
    uint8_t tag[SIV_BLOCK] = {0};
    CHECK(!siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buf, sizeof(buf), &fwu));
    CHECK(!strcmp(siv_update_chunk(&u, 1, tag, buf, 1), "order"));
    CHECK(!strcmp(fake.calls, "p"));
    fake = (test_siv_fake){0};
    CHECK(!siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buf, sizeof(buf), &fwu));
    CHECK(!strcmp(siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buf, sizeof(buf), &fwu), "order"));
    CHECK(!strcmp(fake.calls, "p"));
    for (unsigned timeout = 0; timeout < 2; ++timeout) {
        fake = (test_siv_fake){0};
        CHECK(!siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buf, sizeof(buf), &fwu));
        CHECK(!test_siv_feed(&u, header, 0, 0, 2, 0));
        CHECK(memcmp(u.prefix, tag, SIV_BLOCK) && memcmp(u.prefix, header, SIV_BLOCK));
        const char *reason = timeout ? siv_update_abort(&u, "timeout") : siv_update_finish(&u);
        CHECK(!strcmp(reason, timeout ? "timeout" : "order"));
        test_siv_latch(&u, reason);
        CHECK(!strcmp(fake.calls, "pvswxc"));
    }
    fake = (test_siv_fake){0};
    CHECK(!siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buf, sizeof(buf), &fwu));
    CHECK(!test_siv_feed(&u, header, 0, 0, 2, 0));
    CHECK(!test_siv_feed(&u, header, 1, 1, 2, 0));
    CHECK(!siv_update_finish(&u) && !strcmp(fake.calls, "pvswwfi"));
    CHECK(!memcmp(u.prefix, tag, SIV_BLOCK));
    /* A chunk must fit the caller's buffer, or collecting it would overrun. */
    fake = (test_siv_fake){0};
    CHECK(!strcmp(siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, buf, sizeof(buf) - 1, &fwu),
                  "buffer"));
    CHECK(!strcmp(siv_update_begin(&u, header, sizeof(header), total, b, siv_demo_key, NULL, sizeof(buf), &fwu),
                  "buffer"));
    CHECK(!strcmp(fake.calls, ""));
    /* Callers outside the engine rely on open itself to wipe a bad chunk. */
    uint8_t sealed[32] = {0}, zero[32] = {0};
    memset(sealed, 0x5a, sizeof(sealed));
    CHECK(siv_update_open(b, siv_demo_key, header, 0, 2, tag, sealed, sizeof(sealed)) == SIV_AUTH);
    CHECK(!memcmp(sealed, zero, sizeof(zero)));
}

static void test_siv_corruptions(const siv_backend *b)
{
    uint8_t header[SIV_HEADER_BYTES], other[SIV_HEADER_BYTES], buf[4096];
    uint64_t total = test_siv_header(header, 8193, sizeof(buf));
    memcpy(other, header, sizeof(other));
    other[32] ^= 1;
    for (unsigned install = 0; install < 2; ++install) {
        for (unsigned kind = 0; kind < 7; ++kind) {
            test_siv_fake fake = {0};
            siv_fwu fwu = test_siv_vtable(&fake);
            siv_update u = {0};
            CHECK(!siv_update_begin(&u, kind == 5 ? other : header, sizeof(header), total, b, siv_demo_key,
                                    buf, sizeof(buf), install ? &fwu : NULL));
            uint32_t index = kind < 2 || kind == 5 ? 0u : kind == 6 ? 2u : 1u;
            for (uint32_t i = 0; i < index; ++i) {
                CHECK(!test_siv_feed(&u, header, i, i, 3, 0));
            }
            uint32_t src = kind == 2 ? 0 : kind == 3 ? 2 : index;
            char flip = kind == 0 ? 'v' : kind == 1 ? 'c' : 0;
            CHECK(!strcmp(test_siv_feed(&u, kind == 4 ? other : header, index, src, kind == 6 ? 4u : 3u, flip), "tag"));
            test_siv_latch(&u, "tag");
            CHECK(!strcmp(fake.calls, !install ? "" : index == 0 ? "p" : index == 1 ? "pvswxc" : "pvswwxc"));
        }
        const uint64_t sizes[] = {total - SIV_BLOCK - 1, total - 1, total + 1, total + SIV_BLOCK + sizeof(buf)};
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
            test_siv_fake fake = {0};
            siv_fwu fwu = test_siv_vtable(&fake);
            siv_update u = {0};
            CHECK(!strcmp(siv_update_begin(&u, header, sizeof(header), sizes[i], b, siv_demo_key,
                                           buf, sizeof(buf), install ? &fwu : NULL), "container"));
            CHECK(!fake.used);
        }
    }
}

static void test_siv_link(void)
{
    siv_link link = {0};
    uint8_t frame[SIV_FRAME_BYTES] = {'S', 'V', 0, 0, 0, 0, 64};
    CHECK(siv_link_crc((const uint8_t *)"123456789", 9) == 0xcbf43926u);
    siv_container_put32(frame + SIV_FRAME_BYTES - 4, siv_link_crc(frame, SIV_FRAME_BYTES - 4));
    CHECK(siv_link_check(&link, frame, 64) == SIV_LINK_NEW);
    CHECK(siv_link_check(&link, frame, 1) == SIV_LINK_RETRY);
    frame[50] ^= 1;
    CHECK(siv_link_check(&link, frame, 64) == SIV_LINK_RETRY && link.next == 0);
    frame[50] ^= 1;
    siv_link_acknowledge(&link, frame);
    CHECK(siv_link_check(&link, frame, 1024) == SIV_LINK_DUPLICATE && link.next == 1);
    frame[50] ^= 1;
    siv_container_put32(frame + SIV_FRAME_BYTES - 4, siv_link_crc(frame, SIV_FRAME_BYTES - 4));
    CHECK(siv_link_check(&link, frame, 1024) == SIV_LINK_SEQUENCE && link.next == 1);
}

static void test_siv_fwu(const siv_backend *b)
{
    test_siv_parser(b);
    test_siv_good(b, 8, 4096, "pvsfi");
    test_siv_good(b, 73, 4096, "pvswfi");
    test_siv_good(b, 4097, 4096, "pvswwfi");
    test_siv_good(b, 8192, 4096, "pvswwfi");
    test_siv_good(b, 8193, 4096, "pvswwwfi");
    test_siv_errors(b);
    test_siv_corruptions(b);
    test_siv_link();
    CHECK(!siv_update_accept_guard(1, 0, 1, 1));
    CHECK(!strcmp(siv_update_accept_guard(1, 0, 2, 1), "otp_major"));
    CHECK(!strcmp(siv_update_accept_guard(0, 0, 1, 1), "no_trial"));
    CHECK(!strcmp(siv_update_accept_guard(1, 1, 1, 1), "reboot_pending"));
}

static void test_siv_file(const siv_backend *b, const char *verb, const char *input,
                          const char *output, uint32_t chunk, const char *header_path)
{
    uint8_t header[SIV_HEADER_BYTES], buffer[SIV_CHUNK_MAX], tag[SIV_BLOCK];
    int encrypt = !strcmp(verb, "encrypt");
    CHECK(encrypt || !strcmp(verb, "decrypt"));
    FILE *in = fopen(input, "rb");
    CHECK(in && !fseek(in, 0, SEEK_END));
    long len = ftell(in);
    CHECK(len > 0 && !fseek(in, 0, SEEK_SET));
    uint64_t total = (uint64_t)len;
    if (encrypt) {
        total = test_siv_header(header, (uint32_t)len, chunk);
        if (header_path) {
            FILE *supplied = fopen(header_path, "rb");
            CHECK(supplied && fread(header, 1, sizeof(header), supplied) == sizeof(header));
            CHECK(fgetc(supplied) == EOF && !ferror(supplied) && !fclose(supplied));
        }
    } else {
        CHECK(!header_path);
        CHECK(fread(header, 1, sizeof(header), in) == sizeof(header));
    }
    siv_container c;
    CHECK(!siv_container_parse(&c, header, sizeof(header), total));
    FILE *out = fopen(output, "wb");
    CHECK(out);
    if (encrypt) {
        CHECK(fwrite(header, 1, sizeof(header), out) == sizeof(header));
    }
    int valid = 1;
    for (uint32_t i = 0; i < c.count; ++i) {
        size_t n = siv_container_chunk(&c, i);
        if (!encrypt) {
            CHECK(fread(tag, 1, sizeof(tag), in) == sizeof(tag));
        }
        CHECK(fread(buffer, 1, n, in) == n);
        if (encrypt) {
            CHECK(!test_siv_seal(b, header, i, c.count, buffer, n, tag));
            CHECK(fwrite(tag, 1, sizeof(tag), out) == sizeof(tag));
        } else if (siv_update_open(b, siv_demo_key, header, i, c.count, tag, buffer, n)) {
            valid = 0;
            break;
        }
        CHECK(fwrite(buffer, 1, n, out) == n);
    }
    CHECK(!fclose(out) && !fclose(in));
    if (!valid) {
        CHECK(!remove(output));
        CHECK(valid);
    }
}

int main(int argc, char **argv)
{
    siv_soft state = {0};
    siv_backend backend = siv_soft_backend(&state);
    if (argc == 5 || argc == 6) {
        test_siv_file(&backend, argv[1], argv[2], argv[3], strtoul(argv[4], NULL, 10),
                      argc == 6 ? argv[5] : NULL);
    } else if (argc == 2 && !strcmp(argv[1], "core")) {
        test_siv_core(&backend);
    } else if (argc == 2 && !strcmp(argv[1], "constant")) {
        clock_t start = clock();
        test_siv_good(&backend, 6700000, SIV_CHUNK_MAX, NULL);
        double elapsed = (double)(clock() - start) / CLOCKS_PER_SEC;
        printf("SIV constant memory bytes=6700000 workspace=%u seconds=%.3f\n", SIV_CHUNK_MAX, elapsed);
        CHECK(elapsed < 10.0);
    } else {
        CHECK(argc == 2 && !strcmp(argv[1], "fwu"));
        test_siv_fwu(&backend);
    }
    puts("SIV tests OK");
    return 0;
}
