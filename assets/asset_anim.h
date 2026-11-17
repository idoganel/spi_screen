#ifndef ASSET_ANIM_H
#define ASSET_ANIM_H
#include "asset_pack.h"
typedef struct { const asset_entry_t *entry; void *buffer; uint32_t frame; } asset_anim_t;
asset_error_t asset_anim_begin(asset_anim_t *anim, const asset_entry_t *entry);
/* Caller preserves buffer between calls. Sequential SKIP is O(1); random seek
 * scans backwards through SKIPs and decodes one independent non-SKIP block. */
asset_error_t asset_anim_decode(asset_anim_t *anim, uint32_t frame, void *buffer, size_t capacity);
#endif
