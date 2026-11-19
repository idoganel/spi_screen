#ifndef CC35_WIFI_HIF_H
#define CC35_WIFI_HIF_H
#include <stdint.h>
#include "wifi_hif_stats.h"
#include <ti/drivers/xmem/XMEMWFF3.h>

/* Only the rebuilt SDK HIF translation unit calls these adapters. Flash and
 * other XMEM users retain the SDK implementation and its locking semantics. */
int_fast16_t wifi_xmem_read(XMEM_Handle handle, size_t offset, void *buffer,
                           size_t size, uint_fast16_t flags);
int_fast16_t wifi_xmem_write(XMEM_Handle handle, size_t offset, void *buffer,
                            size_t size, uint_fast16_t flags);
void wifi_hif_init(void);
uint32_t wifi_hif_time_us(void);
int wifi_hif_ns_active(void);
void wifi_hif_snapshot(wifi_hif_stats_t *stats);
void wifi_hif_enter(int write);
void wifi_hif_leave(int result);
#endif
