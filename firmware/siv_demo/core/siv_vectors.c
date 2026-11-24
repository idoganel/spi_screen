#include "siv_vectors.h"

#include <string.h>

static size_t siv_vectors_hex(uint8_t *out, const char *hex)
{
    size_t n = 0;
    while (*hex) {
        unsigned high = (unsigned)(*hex >= 'a' ? *hex - 'a' + 10 : *hex - '0');
        ++hex;
        unsigned low = (unsigned)(*hex >= 'a' ? *hex - 'a' + 10 : *hex - '0');
        ++hex;
        out[n++] = (uint8_t)(high * 16u + low);
    }
    return n;
}

const char *siv_vectors(const siv_backend *backend)
{
    static const struct {
        const char *name, *key, *ad[3], *plain, *sealed;
        size_t count;
    } cases[] = {
        {"rfc_a1", "fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
         {"101112131415161718191a1b1c1d1e1f2021222324252627"},
         "112233445566778899aabbccddee", "85632d07c6e8f37f950acd320a2ecc9340c02b9690c4dc04daef7f6afe5c", 1},
        {"rfc_a2", "7f7e7d7c7b7a79787776757473727170404142434445464748494a4b4c4d4e4f",
         {"00112233445566778899aabbccddeeffdeaddadadeaddadaffeeddccbbaa99887766554433221100",
          "102030405060708090a0", "09f911029d74e35bd84156c5635688c0"},
         "7468697320697320736f6d6520706c61696e7465787420746f20656e6372797074207573696e67205349562d414553",
         "7bdb6e3b432667eb06f4d14bff2fbd0fcb900f2fddbe404326601965c889bf17dba77ceb094fa663b7a3f748ba8af829ea64ad544a272e9c485b62a3fd5c0d", 3},
        /* Section 6 input variations, independently computed with OpenSSL. */
        {"no_ad", "fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", {NULL},
         "000102030405060708090a0b0c0d0e0f", "ab87061923a7da1f2ce6ef8b23aa3b231c863e68fc9511f50d751b5eb1884853", 0},
        {"empty_ad", "fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", {""},
         "000102030405060708090a0b0c0d0e0f", "b6dc1145848b777115a484791b2c88b905dfcd034426f8c051f2e43874beae78", 1},
        {"repeated_ad", "fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", {"", "", "68656c6c6f"},
         "000102030405060708090a0b0c0d0e0f", "42eceb47171d7c2609b1d10719801eca300894e17b00036c59672638feee2f58", 3}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t key[SIV_KEY], ad_bytes[3][64], plain[64], sealed[80], output[80];
        const uint8_t *ad[3] = {ad_bytes[0], ad_bytes[1], ad_bytes[2]};
        size_t ad_len[3];
        siv_vectors_hex(key, cases[i].key);
        for (size_t j = 0; j < cases[i].count; ++j) {
            ad_len[j] = siv_vectors_hex(ad_bytes[j], cases[i].ad[j]);
        }
        size_t len = siv_vectors_hex(plain, cases[i].plain);
        size_t expected = siv_vectors_hex(sealed, cases[i].sealed);
        if (expected != len + SIV_BLOCK || siv_encrypt(backend, key, ad, ad_len, cases[i].count,
                                                        plain, output + SIV_BLOCK, len, output) ||
            memcmp(output, sealed, expected)) {
            return cases[i].name;
        }
        siv_ctx ctx = {0};
        if (siv_decrypt_begin(&ctx, backend, key, ad, ad_len, cases[i].count, sealed, len)) {
            return cases[i].name;
        }
        for (size_t offset = 0; offset < len; ++offset) {
            if (siv_decrypt_update(&ctx, sealed + SIV_BLOCK + offset, output + offset, 1)) {
                return cases[i].name;
            }
        }
        size_t out_len;
        if (siv_decrypt_final(&ctx, NULL, &out_len) || out_len || memcmp(output, plain, len)) {
            return cases[i].name;
        }
        siv_wipe(key, sizeof(key));
        siv_wipe(plain, sizeof(plain));
        siv_wipe(output, sizeof(output));
    }
    return NULL;
}
