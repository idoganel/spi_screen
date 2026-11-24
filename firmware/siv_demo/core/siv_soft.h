#ifndef SIV_SOFT_H
#define SIV_SOFT_H

#include "siv.h"

typedef struct {
    uint8_t mac_key[176], ctr_key[176];
    uint8_t chain[SIV_BLOCK], counter[SIV_BLOCK], stream[SIV_BLOCK];
    size_t used;
} siv_soft;

siv_backend siv_soft_backend(siv_soft *state);

#endif
