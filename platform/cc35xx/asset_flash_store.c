/* XMEM path adapted from doom_cc35/standalone.c; no raw XIP writes. */
#include "asset_flash_store.h"
#include "bringup.h"
#include <stdio.h>
#include <string.h>
#include <ti/drivers/xmem/XMEMWFF3.h>
#include "ti_flash_map_config.h"
#ifndef ASSET_FLASH_TIME_US
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_rtc.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#define ASSET_FLASH_TIME_US() HWREG(RTC_BASE + RTC_O_TIME1U)
#endif

#if CC35_FLASH_MB == 16
/* O1c: the 16 MB W25Q12PW Toolbox OTA map (docs/siv-ota.md). The store sits in front of both vendor
 * slots, so no slot erase can reach it. tools/fw_audit.py --mb16 compares these to the generated map. */
#define ASSET_FLASH_PHYSICAL 0x1b3000U
#define ASSET_FLASH_LOGICAL 0xa01b3000U
#define ASSET_FLASH_NVOCMP 0x2f3000U
#define ASSET_FLASH_KEYS 0x313000U
#define ASSET_FLASH_APP_PHYSICAL 0x31d000U
#define ASSET_FLASH_APP_BYTES 0x671000U
#else
#define ASSET_FLASH_PHYSICAL 0x0db000U
#define ASSET_FLASH_LOGICAL 0xa00db000U
#define ASSET_FLASH_NVOCMP 0x21b000U
#define ASSET_FLASH_KEYS 0x23b000U
#define ASSET_FLASH_APP_PHYSICAL 0x245000U
#define ASSET_FLASH_APP_BYTES 0x1bb000U
#endif
static uint8_t asset_flash_pending[ASSET_STORE_REQUEST_BYTES]
    __attribute__((section(".asset_save_request"), aligned(32)));
static XMEM_Handle asset_flash_handle;
/* Closed by default and permanently closed before boot returns. Neither LEAVE
 * nor a later command can reopen this window after the first radio start. */
static int asset_flash_boot_writes;
static int asset_flash_boot_entered;
static uint32_t asset_flash_previous;
static uint64_t asset_flash_elapsed_us;

int asset_flash_store_layout_valid(void)
{
    return vendor_specific_physical_slot_address == ASSET_FLASH_PHYSICAL &&
        vendor_specific_logical_slot_address == ASSET_FLASH_LOGICAL &&
        vendor_specific_region_size == ASSET_STORE_REGION_BYTES &&
        nvocmp_physical_slot_address == ASSET_FLASH_NVOCMP && key_storage_physical_slot_address == ASSET_FLASH_KEYS &&
        vendor_image_physical_slot_1_address == ASSET_FLASH_APP_PHYSICAL &&
        vendor_image_slot_1_region_size == ASSET_FLASH_APP_BYTES;
}

#if CC35_FLASH_RADIO_TEST
int asset_flash_store_layout(uint32_t *physical, uint32_t *logical)
{
    if (!asset_flash_store_layout_valid()) { return 0; }
    *physical = ASSET_FLASH_PHYSICAL;
    *logical = ASSET_FLASH_LOGICAL;
    return 1;
}
#endif

static uint32_t asset_flash_ms(void *context)
{
    (void)context;
    uint32_t now = ASSET_FLASH_TIME_US();
    asset_flash_elapsed_us += (uint32_t)(now - asset_flash_previous);
    asset_flash_previous = now;
    return (uint32_t)(asset_flash_elapsed_us / 1000U);
}

static int asset_flash_bounds(uint32_t offset, size_t size)
{
    return offset <= ASSET_STORE_REGION_BYTES && size <= ASSET_STORE_REGION_BYTES - offset;
}
static int asset_flash_read(void *context, uint32_t offset, void *data, size_t size)
{
    (void)context;
    int failed = !asset_flash_handle || !asset_flash_bounds(offset, size) ||
        XMEMWFF3_read(asset_flash_handle, offset, data, size, 0) != XMEM_STATUS_SUCCESS;
    (void)asset_flash_ms(NULL);
    return failed;
}
static int asset_flash_erase(void *context, uint32_t offset, size_t size)
{
    (void)context;
    int failed = !asset_flash_boot_writes || !asset_flash_handle || !asset_flash_bounds(offset, size) ||
        XMEMWFF3_erase(asset_flash_handle, offset, size) != XMEM_STATUS_SUCCESS;
    (void)asset_flash_ms(NULL);
    return failed;
}
static int asset_flash_write(void *context, uint32_t offset, const void *data, size_t size)
{
    (void)context;
    /* XMEM CPU-stages each page in internal RAM before secure uDMA. Its
     * FlashWFF3/OSPI critical routines run from CRAM via .TI.ramfunc/BINIT. */
    int failed = !asset_flash_boot_writes || !asset_flash_handle || !asset_flash_bounds(offset, size) ||
        XMEMWFF3_write(asset_flash_handle, offset, (void *)data, size, 0) != XMEM_STATUS_SUCCESS;
    (void)asset_flash_ms(NULL);
    return failed;
}
void asset_flash_store_stage(const asset_store_request_t *request)
{
    asset_store_stage(asset_flash_pending, request);
    cc35_cache_flush();
}

int asset_flash_store_boot(void *psram, uint32_t capacity,
                           const asset_store_info_t *retained, asset_pack_t *stored)
{
    /* A later accidental call cannot reopen storage after Wi-Fi has run. Only
     * the C runtime on the next reset clears this one-way boot latch. */
    if (asset_flash_boot_entered) { cc35_console_write("ASSET STORE refused reason=boot_window_closed\r\n"); return 0; }
    asset_flash_boot_entered = 1;
    /* SDK flash critical sections mask RTOS ticks. The running LFCLK RTC's 1 us
     * view is independent of interrupts (hw_rtc.h); sample each IO for wrap. */
    asset_flash_previous = ASSET_FLASH_TIME_US();
    asset_flash_elapsed_us = 0;
    asset_store_request_t request;
    int requested = !asset_store_request(asset_flash_pending, capacity, &request);
    int had_magic = asset_read_u32(asset_flash_pending) == ASSET_STORE_REQUEST_MAGIC;
    /* Consume before the first erase: even a reset mid-save must not retry or
     * loop. High DRAM NOINIT avoids ROM/BL2's low-DRAM scratch (doom #13). */
    memset(asset_flash_pending, 0, sizeof(asset_flash_pending));
    cc35_cache_flush();
    memset(stored, 0, sizeof(*stored));
    const char *failure = NULL;
    if (had_magic && !requested) { cc35_console_write("ASSET SAVE failed reason=request_invalid\r\n"); }
    if (!asset_flash_store_layout_valid()) { failure = "layout"; }
    if (!failure) {
        XMEM_Params params = {0};
        params.regionBase = ASSET_FLASH_PHYSICAL;
        params.regionStartAddr = ASSET_FLASH_LOGICAL;
        params.regionSize = ASSET_STORE_REGION_BYTES;
        XMEMWFF3_init();
        asset_flash_handle = XMEMWFF3_open(&params);
        if (!asset_flash_handle) { failure = "open"; }
    }
    asset_store_io_t io = {NULL, asset_flash_read, asset_flash_erase, asset_flash_write, asset_flash_ms};
    asset_flash_boot_writes = !failure;
    char text[224];
    if (requested) {
        asset_store_times_t times = {0};
        if (!failure && request.operation == ASSET_STORE_ERASE) { failure = asset_store_erase(&io); }
        else if (!failure) {
            failure = asset_store_matches(&request, retained) ? asset_store_save(&io, psram, retained, &times) : "retained_mismatch";
        }
        if (failure) {
            snprintf(text, sizeof(text), "ASSET %s failed reason=%s\r\n", request.operation == ASSET_STORE_ERASE ? "ERASE" : "SAVE", failure);
        } else if (request.operation == ASSET_STORE_ERASE) { strcpy(text, "ASSET ERASED\r\n"); }
        else {
            snprintf(text, sizeof(text), "ASSET SAVED bytes=%lu crc=%08lx seq=%lu erase_ms=%lu write_ms=%lu verify_ms=%lu\r\n",
                (unsigned long)retained->size, (unsigned long)retained->crc, (unsigned long)retained->sequence,
                (unsigned long)times.erase_ms, (unsigned long)times.write_ms, (unsigned long)times.verify_ms);
        }
        cc35_console_write(text);
    }
    asset_flash_boot_writes = 0;
    /* No flash DMA while the radio runs. Cold boot copies through SDK's internal
     * bounce into the existing PSRAM region, then validates the opaque pack.
     * This copy deliberately has no retained header: its source stays 'store'. */
    if (!retained && asset_flash_handle) {
        asset_store_info_t info;
        const char *reason = asset_store_load(&io, psram, capacity, stored, &info);
        snprintf(text, sizeof(text), "ASSET STORE %s%s%s bytes=%lu seq=%lu capacity=%u\r\n",
            reason ? "unavailable" : "loaded", reason ? " reason=" : "", reason ? reason : "",
            (unsigned long)stored->size, (unsigned long)(reason ? 0 : info.sequence), ASSET_STORE_CAPACITY);
        cc35_console_write(text);
    } else if (!retained && failure) {
        snprintf(text, sizeof(text), "ASSET STORE unavailable reason=%s\r\n", failure);
        cc35_console_write(text);
    }
    if (asset_flash_handle) { (void)XMEMWFF3_close(asset_flash_handle); asset_flash_handle = NULL; }
    return stored->count != 0;
}
