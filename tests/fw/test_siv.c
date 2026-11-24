#include "siv.h"
#include "siv_container.h"
#include "siv_install.h"
#include "siv_soft.h"
#include "siv_vectors.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    uint8_t *change;
    unsigned validate, start, writes, finish, install, cancel, clean;
    size_t offset;
} test_siv_fake;

static const char *test_siv_validate(void *state, const siv_container *c, const uint8_t *p)
{
    test_siv_fake *fake = state;
    ++fake->validate;
    return siv_container_version(c, "1.1.0.0") && p[0] == 0x12 ? NULL : "manifest";
}

static int test_siv_start(void *state, const uint8_t *p, size_t n)
{
    test_siv_fake *fake = state;
    CHECK(p[0] == 0x12 && n == 8);
    ++fake->start;
    fake->offset = n;
    if (fake->change) {
        *fake->change ^= 1;
    }
    return 0;
}

static int test_siv_write(void *state, size_t offset, const uint8_t *data, size_t n)
{
    test_siv_fake *fake = state;
    CHECK(offset == fake->offset && data && n);
    ++fake->writes;
    fake->offset += n;
    return 0;
}

static int test_siv_finish(void *state)
{
    ++((test_siv_fake *)state)->finish;
    return 0;
}

static int test_siv_install(void *state)
{
    ++((test_siv_fake *)state)->install;
    return 0;
}

static int test_siv_cancel(void *state)
{
    ++((test_siv_fake *)state)->cancel;
    return 0;
}

static int test_siv_clean(void *state)
{
    test_siv_fake *fake = state;
    CHECK(fake->cancel == 1);
    ++fake->clean;
    return 0;
}

static void test_siv_fwu(const siv_backend *b)
{
    uint8_t data[160] = {0}, plain[73] = {0x12}, scratch[13], manifest[8];
    size_t header = siv_container_header(data, sizeof(data), sizeof(plain), "1.1.0.0");
    CHECK(header == 44);
    size_t total = header + SIV_BLOCK + sizeof(plain);
    siv_container c;
    for (size_t n = 0; n < total; ++n) {
        CHECK(siv_container_parse(&c, data, n) == SIV_ERROR);
    }
    CHECK(siv_container_parse(&c, data, total + 1) == SIV_ERROR);
    CHECK(siv_container_parse(&c, data, SIV_CONTAINER_MAX + 1) == SIV_ERROR);
    const size_t fields[] = {0, 4, 6, 8, 12, 16, 20};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        data[fields[i]] ^= 0x80;
        CHECK(siv_container_parse(&c, data, total) == SIV_ERROR);
        data[fields[i]] ^= 0x80;
    }
    /* Total length still adds up, but one header byte belongs to no AD string. */
    ++data[4];
    --data[8];
    CHECK(siv_container_parse(&c, data, total) == SIV_ERROR);
    --data[4];
    ++data[8];
    CHECK(!siv_container_parse(&c, data, total));
    CHECK(!siv_encrypt(b, siv_demo_key, c.ad, c.ad_len, c.ad_count, plain, data + header + 16,
                       sizeof(plain), data + header));
    test_siv_fake fake = {0};
    const siv_fwu fwu = {&fake, sizeof(manifest), test_siv_validate, test_siv_start, test_siv_write,
                         test_siv_finish, test_siv_install, test_siv_cancel, test_siv_clean};
    data[header] ^= 1;
    CHECK(!siv_container_parse(&c, data, total));
    CHECK(!strcmp(siv_install(&c, b, siv_demo_key, scratch, sizeof(scratch), manifest, &fwu), "tag"));
    CHECK(!fake.validate && !fake.start && !fake.writes && !fake.finish && !fake.install && !fake.cancel && !fake.clean);
    data[header] ^= 1;
    CHECK(!siv_container_parse(&c, data, total));
    fake.change = data + total - 1;
    CHECK(!strcmp(siv_install(&c, b, siv_demo_key, scratch, sizeof(scratch), manifest, &fwu), "tag"));
    CHECK(fake.validate == 1 && fake.start == 1 && fake.writes && !fake.finish && !fake.install);
    CHECK(fake.cancel == 1 && fake.clean == 1);
    *fake.change ^= 1;
    memset(&fake, 0, sizeof(fake));
    CHECK(!siv_install(&c, b, siv_demo_key, scratch, sizeof(scratch), manifest, &fwu));
    CHECK(fake.start == 1 && fake.offset == sizeof(plain) && fake.finish == 1 && fake.install == 1);
    CHECK(!fake.cancel && !fake.clean);
    for (size_t i = 0; i < sizeof(manifest); ++i) { CHECK(manifest[i] == 0); }
    for (size_t i = 0; i < sizeof(scratch); ++i) { CHECK(scratch[i] == 0); }
}

static void test_siv_file(const siv_backend *b, const char *verb, const char *input,
                          const char *output, const char *version)
{
    static uint8_t data[SIV_CONTAINER_MAX], result[SIV_CONTAINER_MAX];
    FILE *file = fopen(input, "rb");
    CHECK(file);
    size_t n = fread(data, 1, sizeof(data), file);
    CHECK(!ferror(file) && fgetc(file) == EOF && !ferror(file));
    CHECK(!fclose(file));
    siv_container c;
    if (!strcmp(verb, "encrypt")) {
        size_t header = siv_container_header(result, sizeof(result), n, version);
        CHECK(header && !siv_container_parse(&c, result, header + 16 + n));
        CHECK(!siv_encrypt(b, siv_demo_key, c.ad, c.ad_len, c.ad_count, data, result + header + 16, n, result + header));
        n += header + 16;
    } else {
        CHECK(!strcmp(verb, "decrypt") && !siv_container_parse(&c, data, n));
        siv_ctx ctx = {0};
        CHECK(!siv_decrypt_begin(&ctx, b, siv_demo_key, c.ad, c.ad_len, c.ad_count, c.tag, c.plaintext_len));
        for (size_t offset = 0; offset < c.plaintext_len;) {
            size_t take = c.plaintext_len - offset;
            if (take > 997) { take = 997; }
            CHECK(!siv_decrypt_update(&ctx, c.ciphertext + offset, result + offset, take));
            offset += take;
        }
        size_t final;
        CHECK(!siv_decrypt_final(&ctx, NULL, &final));
        n = c.plaintext_len;
    }
    file = fopen(output, "wb");
    CHECK(file && fwrite(result, 1, n, file) == n && !fclose(file));
}

int main(int argc, char **argv)
{
    siv_soft state = {0};
    siv_backend backend = siv_soft_backend(&state);
    if (argc == 5) {
        test_siv_file(&backend, argv[1], argv[2], argv[3], argv[4]);
    } else if (argc == 2 && !strcmp(argv[1], "core")) {
        test_siv_core(&backend);
    } else {
        CHECK(argc == 2 && !strcmp(argv[1], "fwu"));
        test_siv_fwu(&backend);
    }
    puts("SIV tests OK");
    return 0;
}
