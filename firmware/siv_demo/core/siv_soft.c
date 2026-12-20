#include "siv_soft.h"

#include <string.h>

/* Table-driven reference AES is not hardened against timing attacks.
 * Use only with public test keys. */
static const uint8_t siv_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static uint8_t siv_xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ (0x1bu & (0u - (x >> 7))));
}

static void siv_expand(uint8_t round_keys[176], const uint8_t key[16])
{
    uint8_t rcon = 1;
    memcpy(round_keys, key, 16);
    for (size_t i = 16; i < 176; i += 16) {
        round_keys[i] = round_keys[i - 16] ^ siv_sbox[round_keys[i - 3]] ^ rcon;
        round_keys[i + 1] = round_keys[i - 15] ^ siv_sbox[round_keys[i - 2]];
        round_keys[i + 2] = round_keys[i - 14] ^ siv_sbox[round_keys[i - 1]];
        round_keys[i + 3] = round_keys[i - 13] ^ siv_sbox[round_keys[i - 4]];
        for (size_t j = 4; j < 16; ++j) {
            round_keys[i + j] = round_keys[i + j - 16] ^ round_keys[i + j - 4];
        }
        rcon = siv_xtime(rcon);
    }
}

static void siv_aes(const uint8_t keys[176], const uint8_t in[16], uint8_t out[16])
{
    uint8_t state[16];
    for (size_t i = 0; i < 16; ++i) {
        state[i] = in[i] ^ keys[i];
    }
    for (size_t round = 1; round <= 10; ++round) {
        uint8_t next[16];
        for (size_t col = 0; col < 4; ++col) {
            for (size_t row = 0; row < 4; ++row) {
                next[4 * col + row] = siv_sbox[state[4 * ((col + row) % 4) + row]];
            }
        }
        for (size_t i = 0; i < 16; i += 4) {
            if (round != 10) {
                uint8_t first = next[i];
                uint8_t all = first ^ next[i + 1] ^ next[i + 2] ^ next[i + 3];
                next[i] ^= all ^ siv_xtime(first ^ next[i + 1]);
                next[i + 1] ^= all ^ siv_xtime(next[i + 1] ^ next[i + 2]);
                next[i + 2] ^= all ^ siv_xtime(next[i + 2] ^ next[i + 3]);
                next[i + 3] ^= all ^ siv_xtime(next[i + 3] ^ first);
            }
            for (size_t j = 0; j < 4; ++j) {
                state[i + j] = next[i + j] ^ keys[round * 16 + i + j];
            }
        }
        siv_wipe(next, sizeof(next));
    }
    memcpy(out, state, sizeof(state));
    siv_wipe(state, sizeof(state));
}

static void siv_soft_double(uint8_t b[16])
{
    uint8_t reduction = (uint8_t)(0x87u & (0u - (b[0] >> 7)));
    for (size_t i = 0; i < 15; ++i) {
        b[i] = (uint8_t)((b[i] << 1) | (b[i + 1] >> 7));
    }
    b[15] = (uint8_t)((b[15] << 1) ^ reduction);
}

static int siv_soft_cmac_start(void *state, const uint8_t *key)
{
    siv_soft *s = state;
    siv_expand(s->mac_key, key);
    memset(s->chain, 0, sizeof(s->chain));
    return SIV_OK;
}

static int siv_soft_cmac_update(void *state, const uint8_t *in, size_t len)
{
    siv_soft *s = state;
    for (size_t offset = 0; offset < len; offset += 16) {
        for (size_t i = 0; i < 16; ++i) {
            s->chain[i] ^= in[offset + i];
        }
        siv_aes(s->mac_key, s->chain, s->chain);
    }
    return SIV_OK;
}

static int siv_soft_cmac_final(void *state, const uint8_t *in, size_t len, uint8_t *tag)
{
    siv_soft *s = state;
    uint8_t subkey[16] = {0};
    if (len > 16) {
        siv_soft_cmac_update(s, in, 16);
        in += 16;
        len -= 16;
    }
    siv_aes(s->mac_key, subkey, subkey);
    siv_soft_double(subkey);
    if (len < 16) {
        siv_soft_double(subkey);
        subkey[len] ^= 0x80;
    }
    for (size_t i = 0; i < len; ++i) {
        subkey[i] ^= in[i];
    }
    siv_soft_cmac_update(s, subkey, 16);
    memcpy(tag, s->chain, 16);
    siv_wipe(subkey, sizeof(subkey));
    siv_wipe(s->mac_key, sizeof(s->mac_key));
    siv_wipe(s->chain, sizeof(s->chain));
    return SIV_OK;
}

static int siv_soft_ctr_start(void *state, const uint8_t *key, const uint8_t *iv)
{
    siv_soft *s = state;
    siv_expand(s->ctr_key, key);
    memcpy(s->counter, iv, 16);
    s->used = 16;
    return SIV_OK;
}

static int siv_soft_ctr_update(void *state, const uint8_t *in, uint8_t *out, size_t len)
{
    siv_soft *s = state;
    for (size_t i = 0; i < len; ++i) {
        if (s->used == 16) {
            siv_aes(s->ctr_key, s->counter, s->stream);
            for (size_t j = 16; j && ++s->counter[j - 1] == 0; --j) {
            }
            s->used = 0;
        }
        out[i] = in[i] ^ s->stream[s->used++];
    }
    return SIV_OK;
}

static int siv_soft_ctr_final(void *state)
{
    siv_soft *s = state;
    siv_wipe(s->ctr_key, sizeof(s->ctr_key));
    siv_wipe(s->counter, sizeof(s->counter));
    siv_wipe(s->stream, sizeof(s->stream));
    s->used = 0;
    return SIV_OK;
}

static void siv_soft_abort(void *state)
{
    siv_wipe(state, sizeof(siv_soft));
}

siv_backend siv_soft_backend(siv_soft *state)
{
    static const siv_ops ops = {siv_soft_cmac_start, siv_soft_cmac_update, siv_soft_cmac_final,
                                siv_soft_ctr_start, siv_soft_ctr_update, siv_soft_ctr_final, siv_soft_abort};
    return (siv_backend){.ops = &ops, .state = state};
}
