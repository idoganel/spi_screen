#ifndef SIV_VECTORS_H
#define SIV_VECTORS_H

#include "siv.h"

/* Returns the failing case, or NULL. Shared by host and board KATs. */
const char *siv_vectors(const siv_backend *backend);

#endif
