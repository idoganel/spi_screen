#include "wifi_hif.h"
#include <string.h>
#include <ti/drivers/dpl/HwiP.h>

#ifndef CC35_WIFI_BOUNCE_CPU
#define CC35_WIFI_BOUNCE_CPU 1
#endif
static wifi_hif_stats_t wifi_hif_stats;

static int_fast16_t wifi_xmem_copy(XMEM_Handle handle, size_t offset, void *buffer,
                                   size_t size, uint_fast16_t flags, int write)
{
    XMEMWFF3_Object *object = handle == NULL ? NULL : handle->object;
    uint32_t start = wifi_hif_time_us();
    int_fast16_t result;
    /* HIF owns its staging buffer and serializes calls in the transport task.
     * A CPU copy keeps all PSRAM accesses in the CPU cache coherency domain:
     * no secure uDMA queueing or interrupt-masked whole-cache flush/invalidate.
     * Reject any future non-PSRAM/unsupported use instead of silently changing
     * flash semantics. The SDK handle's offset is relative to regionStartAddr. */
    if (object == NULL || !object->opened || object->deviceNum != XMEM_MEM_PSRAM ||
        buffer == NULL || size == 0 || flags != 0 || offset > object->regionSize ||
        size > object->regionSize - offset) {
        ++wifi_hif_stats.errors;
        return XMEM_STATUS_INVALID_PARAMS;
    }
    if (wifi_hif_ns_active()) { ++wifi_hif_stats.ns_overlap; }
#if CC35_WIFI_BOUNCE_CPU
    uint8_t *psram = (uint8_t *)(uintptr_t)object->regionStartAddr + offset;
    if (write) { memcpy(psram, buffer, size); }
    else { memcpy(buffer, psram, size); }
    result = XMEM_STATUS_SUCCESS;
#else
    /* Diagnostic control build only; never selected at runtime mid-transfer. */
    ++wifi_hif_stats.secure_calls;
    result = write ? XMEMWFF3_write(handle, offset, buffer, size, flags) :
                     XMEMWFF3_read(handle, offset, buffer, size, flags);
#endif
    if (write) { ++wifi_hif_stats.writes; wifi_hif_stats.write_bytes += (uint32_t)size; }
    else { ++wifi_hif_stats.reads; wifi_hif_stats.read_bytes += (uint32_t)size; }
    if (result != XMEM_STATUS_SUCCESS) { ++wifi_hif_stats.errors; }
    uint32_t elapsed = wifi_hif_time_us() - start;
    if (elapsed > wifi_hif_stats.max_us) { wifi_hif_stats.max_us = elapsed; }
    return result;
}

int_fast16_t wifi_xmem_read(XMEM_Handle handle, size_t offset, void *buffer,
                           size_t size, uint_fast16_t flags)
{
    return wifi_xmem_copy(handle, offset, buffer, size, flags, 0);
}

int_fast16_t wifi_xmem_write(XMEM_Handle handle, size_t offset, void *buffer,
                            size_t size, uint_fast16_t flags)
{
    return wifi_xmem_copy(handle, offset, buffer, size, flags, 1);
}

void wifi_hif_enter(int write)
{
    if (write) { ++wifi_hif_stats.hif_writes; }
    else { ++wifi_hif_stats.hif_reads; }
    wifi_hif_stats.hif_start_us = wifi_hif_time_us();
    wifi_hif_stats.hif_active = write ? 2u : 1u;
}

void wifi_hif_leave(int result)
{
    uint32_t elapsed = wifi_hif_time_us() - wifi_hif_stats.hif_start_us;
    if (elapsed > wifi_hif_stats.hif_max_us) { wifi_hif_stats.hif_max_us = elapsed; }
    wifi_hif_stats.hif_active = 0;
    if (result != 0) {
        ++wifi_hif_stats.hif_errors;
        wifi_hif_stats.hif_last_error = (uint32_t)result;
    }
}

void wifi_hif_snapshot(wifi_hif_stats_t *stats)
{
    uintptr_t key = HwiP_disable();
    *stats = wifi_hif_stats;
    HwiP_restore(key);
}
