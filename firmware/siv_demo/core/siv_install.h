#ifndef SIV_INSTALL_H
#define SIV_INSTALL_H

#include "siv_container.h"

typedef struct {
    void *state;
    size_t manifest_len;
    const char *(*validate)(void *, const siv_container *, const uint8_t *);
    int (*start)(void *, const uint8_t *, size_t);
    int (*write)(void *, size_t, const uint8_t *, size_t);
    int (*finish)(void *);
    int (*install)(void *);
    int (*cancel)(void *);
    int (*clean)(void *);
} siv_fwu;

/* A NULL result denotes success. Pass NULL fwu for verification alone. */
const char *siv_install(const siv_container *c, const siv_backend *b, const uint8_t key[SIV_KEY],
                        uint8_t *scratch, size_t capacity, uint8_t *manifest, const siv_fwu *fwu);

#endif
