#ifndef SIV_HSM_H
#define SIV_HSM_H

#include "siv.h"

#ifndef SIV_HSM_CHUNK
#define SIV_HSM_CHUNK 16384u
#endif

/* One task owns these handles and both segmented operations. */
const char *siv_hsm_open(void);
const char *siv_hsm_error(void);
const siv_backend *siv_hsm_backend(void);
void siv_hsm_addresses(const void **input, const void **output);

#endif
