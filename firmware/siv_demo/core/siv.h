#ifndef SIV_H
#define SIV_H

#include <stddef.h>
#include <stdint.h>

enum { SIV_BLOCK = 16, SIV_KEY = 32, SIV_MAX_AD = 126 };
enum { SIV_OK = 0, SIV_ERROR = -1, SIV_AUTH = -2 };

/* One operation per backend instance. CMAC update accepts complete blocks;
 * final accepts 0..31 bytes. CTR update produces exactly its input length.
 * Abort is idempotent and clears both operations, including partial startups. */
typedef struct {
    int (*cmac_start)(void *, const uint8_t key[SIV_BLOCK]);
    int (*cmac_update)(void *, const uint8_t *, size_t);
    int (*cmac_final)(void *, const uint8_t *, size_t, uint8_t tag[SIV_BLOCK]);
    int (*ctr_start)(void *, const uint8_t key[SIV_BLOCK], const uint8_t iv[SIV_BLOCK]);
    int (*ctr_update)(void *, const uint8_t *, uint8_t *, size_t);
    int (*ctr_final)(void *);
    void (*abort)(void *);
} siv_ops;

typedef struct {
    const siv_ops *ops;
    void *state;
    /* Optional private, disjoint record output. Must survive a successful
     * final/abort cleanup until the synchronous update consumer wipes it. */
    uint8_t *record;
    size_t record_size;
} siv_backend;

typedef struct {
    const siv_backend *backend;
    size_t remaining;
    size_t tail_len;
    uint8_t d[SIV_BLOCK];
    uint8_t tag[SIV_BLOCK];
    uint8_t tail[2 * SIV_BLOCK];
    unsigned state;
} siv_ctx;

/* Initialize with {0}. Use a fresh zero-initialized context for each message.
 * An error or explicit abort permanently invalidates that operation. */
int siv_decrypt_begin(siv_ctx *ctx, const siv_backend *backend, const uint8_t key[SIV_KEY],
                      const uint8_t *const ad[], const size_t ad_len[], size_t ad_count,
                      const uint8_t tag[SIV_BLOCK], size_t total_len);
/* SIV2 only. Save D after AD[0] on the first record (may overwrite AD[0]).
 * Reuse only within the same immutable key/header session. */
int siv_decrypt_begin_record(siv_ctx *ctx, const siv_backend *backend, const uint8_t key[SIV_KEY],
                             const uint8_t *const ad[2], const size_t ad_len[2],
                             const uint8_t tag[SIV_BLOCK], size_t total_len,
                             uint8_t prefix[SIV_BLOCK], int reuse);
/* All output is unverified until final returns SIV_OK. Keep it private and
 * wipe it on failure. Input and output may be identical or disjoint. */
int siv_decrypt_update(siv_ctx *ctx, const uint8_t *in, uint8_t *out, size_t len);
/* Update emits all plaintext. Final emits zero bytes and accepts a NULL out. */
int siv_decrypt_final(siv_ctx *ctx, uint8_t *out, size_t *out_len);
void siv_abort(siv_ctx *ctx);
int siv_encrypt(const siv_backend *backend, const uint8_t key[SIV_KEY],
                const uint8_t *const ad[], const size_t ad_len[], size_t ad_count,
                const uint8_t *in, uint8_t *out, size_t len, uint8_t tag[SIV_BLOCK]);
void siv_wipe(void *data, size_t len);

#endif
