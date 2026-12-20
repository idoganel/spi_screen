#ifndef SIV_UPDATE_H
#define SIV_UPDATE_H

#include "siv_container.h"

typedef struct {
    void *state;
    size_t manifest_len;
    const char *(*preflight)(void *, const siv_container *);
    const char *(*validate)(void *, const siv_container *, const uint8_t *);
    int (*start)(void *, const uint8_t *, size_t);
    int (*write)(void *, size_t, const uint8_t *, size_t);
    int (*finish)(void *);
    int (*install)(void *);
    int (*cancel)(void *);
    int (*clean)(void *);
} siv_fwu;

typedef struct {
    siv_container container;
    /* After the first record only the derived state is needed. */
    union {
        uint8_t header[SIV_HEADER_BYTES];
        uint8_t prefix[SIV_BLOCK];
    };
    const siv_backend *backend;
    const uint8_t *key;
    const siv_fwu *fwu;
    uint8_t *buffer;
    size_t capacity;
    uint32_t next;
    const char *error;
    int active, started;
} siv_update;

/* Zero-initialize before the first begin. Borrow the backend, key, buffer and
 * FWU for the session. A NULL FWU selects verification without flash access.
 * NULL results denote success. Preflight must be read-only. */
const char *siv_update_begin(siv_update *u, const uint8_t *header, size_t header_len, uint64_t file_len,
                             const siv_backend *backend, const uint8_t key[SIV_KEY],
                             uint8_t *buffer, size_t capacity, const siv_fwu *fwu);
const char *siv_update_chunk(siv_update *u, uint32_t index, const uint8_t tag[SIV_BLOCK],
                             uint8_t *buffer, size_t len);
const char *siv_update_finish(siv_update *u);
const char *siv_update_abort(siv_update *u, const char *reason);

/* A private in-place buffer is mandatory. Wipes on authentication failure. */
int siv_update_open(const siv_backend *backend, const uint8_t key[SIV_KEY],
                    const uint8_t header[SIV_HEADER_BYTES], uint32_t index, uint32_t count,
                    const uint8_t tag[SIV_BLOCK], uint8_t *buffer, size_t len);
const char *siv_update_accept_guard(int trial, int reboot_pending, uint8_t running_major, uint8_t primary_major);

#endif
