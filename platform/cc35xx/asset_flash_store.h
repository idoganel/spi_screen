#ifndef ASSET_FLASH_STORE_H
#define ASSET_FLASH_STORE_H
#include "asset_store.h"
/* Console task only, before LVGL and Wi-Fi. Store loads into the caller's PSRAM
 * only if no retained pack passed validation. All XMEM handles close on return. */
int asset_flash_store_boot(void *psram, uint32_t capacity,
                           const asset_store_info_t *retained, asset_pack_t *stored);
void asset_flash_store_stage(const asset_store_request_t *request);
/* Shared by the opt-in experiment, before opening its independently bounded handle. */
int asset_flash_store_layout_valid(void);
#if CC35_FLASH_RADIO_TEST
int asset_flash_store_layout(uint32_t *physical, uint32_t *logical);
#endif
#endif
