#include "siv_app.h"
#include "siv_hsm.h"
#include "siv_soft.h"
#include "siv_vectors.h"

#include <string.h>

static int siv_kat_decrypt(const siv_backend *b, const uint8_t *const ad[], const size_t ad_len[], size_t count,
                           const uint8_t *plain, uint8_t *cipher, size_t n, const uint8_t *tag, size_t chunk)
{
    siv_ctx ctx = {0};
    if (siv_decrypt_begin(&ctx, b, siv_demo_key, ad, ad_len, count, tag, n)) {
        return SIV_ERROR;
    }
    for (size_t i = 0; i < n;) {
        size_t len = n - i < chunk ? n - i : chunk;
        if (siv_decrypt_update(&ctx, cipher + i, cipher + i, len)) {
            return SIV_ERROR;
        }
        i += len;
    }
    size_t final;
    return siv_decrypt_final(&ctx, NULL, &final) || final || memcmp(cipher, plain, n) ? SIV_ERROR : SIV_OK;
}

static int siv_kat_abort(const siv_backend *b)
{
    uint8_t data[32] = {0};
    uint8_t tag[16];
    siv_ctx ctx = {0};
    size_t n;
    if (siv_encrypt(b, siv_demo_key, NULL, NULL, 0, data, data, sizeof(data), tag) ||
        siv_decrypt_begin(&ctx, b, siv_demo_key, NULL, NULL, 0, tag, sizeof(data)) ||
        siv_decrypt_update(&ctx, data, data, sizeof(data))) {
        return SIV_ERROR;
    }
    siv_abort(&ctx);
    if (!siv_decrypt_final(&ctx, NULL, &n)) {
        return SIV_ERROR;
    }
    return siv_encrypt(b, siv_demo_key, NULL, NULL, 0, data, data, sizeof(data), tag);
}

static int siv_kat_tamper(const siv_backend *b)
{
    uint8_t image[128] = {0};
    const size_t n = 47;
    const size_t header = SIV_HEADER_BYTES;
    const size_t total = header + SIV_BLOCK + n;
    uint8_t file_id[SIV_BLOCK] = {0}, position[8];
    siv_container_ad(position, 0, 1);
    const uint8_t *ad[] = {image, position};
    const size_t lens[] = {header, sizeof(position)};
    if (siv_container_header(image, (uint32_t)n, 4096, (siv_version){1, 0, 0, 0}, file_id) ||
        siv_encrypt(b, siv_demo_key, ad, lens, 2, image + header + SIV_BLOCK,
                    image + header + SIV_BLOCK, n, image + header)) {
        return SIV_ERROR;
    }
    siv_container c;
    if (siv_container_parse(&c, image, header, total - 1)) {
        const size_t offsets[] = {6, 32, header, header + SIV_BLOCK};
        for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
            image[offsets[i]] ^= 1;
            siv_update update = {0};
            const char *why = siv_update_begin(&update, image, header, total, b, siv_demo_key,
                                               siv_app_work, SIV_WORK_CHUNK, NULL);
            if (!why) {
                memcpy(siv_app_work, image + header + SIV_BLOCK, n);
                why = siv_update_chunk(&update, 0, image + header, siv_app_work, n);
            }
            image[offsets[i]] ^= 1;
            if (!why || strcmp(why, i == 0 ? "container" : "tag")) {
                return SIV_ERROR;
            }
        }
        return SIV_OK;
    }
    return SIV_ERROR;
}

const char *siv_app_kat(void)
{
    siv_soft state;
    siv_backend soft = siv_soft_backend(&state);
    const siv_backend *hsm = siv_hsm_backend();
    const char *reason = siv_vectors(&soft);
    if (reason) {
        siv_app_print("SIV DATA backend=software vector=%s\r\n", reason);
        return reason;
    }
    if (siv_hsm_error()) {
        return siv_hsm_error();
    }
    reason = siv_vectors(hsm);
    if (reason) {
        siv_app_print("SIV DATA backend=hsm vector=%s\r\n", reason);
        return reason;
    }
    if (siv_kat_abort(hsm) || siv_kat_abort(&soft)) {
        return "abort";
    }
    if (siv_kat_tamper(hsm) || siv_kat_tamper(&soft)) {
        return "tamper";
    }
    static const size_t long_lengths[] = {4095, 4096, 4097};
    static const size_t chunks[] = {1, 7, 16, 31, 256, 1024, 4096};
    uint8_t plain[4097];
    uint32_t random = 0x5297a128u;
    for (size_t i = 0; i < sizeof(plain); ++i) {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        plain[i] = (uint8_t)random;
    }
    /* Empty AD is a separate input from no AD. The large cases drive both
     * segmented operations in the same HSM session across many updates. */
    const uint8_t *ad[] = {NULL, plain};
    const size_t lens[] = {0, 31};
    for (size_t i = 0; i < 104; ++i) {
        size_t n = i <= 100 ? i : long_lengths[i - 101];
        size_t count = i % 3;
        uint8_t hsm_tag[16], soft_tag[16];
        if (siv_encrypt(&soft, siv_demo_key, ad, lens, count, plain, siv_app_work, n, soft_tag) ||
            siv_encrypt(hsm, siv_demo_key, ad, lens, count, plain, siv_app_output, n, hsm_tag) ||
            memcmp(hsm_tag, soft_tag, 16) || memcmp(siv_app_work, siv_app_output, n)) {
            siv_app_print("SIV DATA kat=len%lu operation=encrypt\r\n", (unsigned long)n);
            return "round_trip";
        }
        for (size_t j = 0; j < sizeof(chunks) / sizeof(chunks[0]); ++j) {
            if (siv_kat_decrypt(hsm, ad, lens, count, plain, siv_app_work, n, soft_tag, chunks[j]) ||
                siv_kat_decrypt(&soft, ad, lens, count, plain, siv_app_output, n, hsm_tag, chunks[j])) {
                siv_app_print("SIV DATA kat=len%lu chunk=%lu operation=decrypt\r\n",
                              (unsigned long)n, (unsigned long)chunks[j]);
                return "round_trip";
            }
            memcpy(siv_app_work, plain, n);
            if (siv_encrypt(&soft, siv_demo_key, ad, lens, count, siv_app_work, siv_app_work, n, soft_tag)) {
                return "round_trip";
            }
            memcpy(siv_app_output, siv_app_work, n);
        }
    }
    siv_wipe(plain, sizeof(plain));
    siv_wipe(siv_app_work, SIV_WORK_CHUNK);
    siv_wipe(siv_app_output, SIV_WORK_CHUNK);
    siv_app_print("SIV DATA kat=rfc_a1,rfc_a2,ad_cases,round_trip,tamper,interleave,abort backends=hsm,software\r\n");
    return NULL;
}
