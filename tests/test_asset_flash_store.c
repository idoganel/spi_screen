/* Production boot adapter with fake XMEM and retained arrays, no SDK or hardware. */
#include <stdint.h>
static uint32_t test_time_us(void);
#define ASSET_FLASH_TIME_US() test_time_us()
#define __attribute__(x)
#include "../platform/cc35xx/asset_flash_store.c"
#include "asset_encode.h"
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
uint32_t vendor_specific_physical_slot_address = 0xdb000, vendor_specific_logical_slot_address = 0xa00db000,
    vendor_specific_region_size = 0x140000, nvocmp_physical_slot_address = 0x21b000,
    key_storage_physical_slot_address = 0x23b000, vendor_image_physical_slot_1_address = 0x245000,
    vendor_image_slot_1_region_size = 0x1bb000;
static uint8_t test_flash[ASSET_STORE_REGION_BYTES], test_psram[ASSET_STORE_CAPACITY];
static unsigned test_erases, test_writes, test_reads, test_flushes, test_closes;
static int test_fail_write;
static uint32_t test_clock;
static char test_output[4096];
static uint32_t test_time_us(void) { test_clock += 1000; return test_clock; }
void cc35_cache_flush(void) { ++test_flushes; }
void cc35_console_write(const char *text) { CHECK(strlen(text) + strlen(test_output) < sizeof(test_output)); strcat(test_output, text); }
void XMEMWFF3_init(void) { }
XMEM_Handle XMEMWFF3_open(XMEM_Params *params)
{ CHECK(params->regionBase == 0xdb000 && params->regionStartAddr == 0xa00db000 && params->regionSize == sizeof(test_flash)); return (void *)1; }
int XMEMWFF3_close(XMEM_Handle handle) { CHECK(handle == (void *)1); ++test_closes; return 0; }
int XMEMWFF3_read(XMEM_Handle handle, size_t offset, void *data, size_t size, unsigned flags)
{ CHECK(handle && !flags && offset + size <= sizeof(test_flash)); ++test_reads; memcpy(data, test_flash + offset, size); return 0; }
int XMEMWFF3_write(XMEM_Handle handle, size_t offset, void *data, size_t size, unsigned flags)
{
    CHECK(handle && !flags && offset + size <= sizeof(test_flash)); ++test_writes;
    if (test_fail_write) { return -1; }
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; ++i) { CHECK((test_flash[offset + i] & bytes[i]) == bytes[i]); test_flash[offset + i] &= bytes[i]; }
    return 0;
}
int XMEMWFF3_erase(XMEM_Handle handle, size_t offset, size_t size)
{ CHECK(handle && offset + size <= sizeof(test_flash)); ++test_erases; memset(test_flash + offset, 255, size); return 0; }
static int test_boot(const asset_store_info_t *retained, asset_pack_t *pack)
{
    /* Model C startup while preserving only NOINIT handoff and PSRAM. */
    asset_flash_boot_entered = 0;
    test_output[0] = 0;
    int result = asset_flash_store_boot(test_psram, sizeof(test_psram), retained, pack);
    CHECK(!asset_flash_handle && !asset_flash_boot_writes);
    for (unsigned i = 0; i < sizeof(asset_flash_pending); ++i) { CHECK(!asset_flash_pending[i]); }
    return result;
}
int main(void)
{
    uint8_t rgb[12] = {0}; asset_encoder_t encoder; asset_blob_t blob = {0};
    CHECK(asset_encode_begin(&encoder, "fixture", ASSET_IMAGE, 2, 2, 30, 0, 0, 0, 1));
    CHECK(asset_encode_frame(&encoder, rgb)); CHECK(asset_encode_finish(&encoder, NULL, &blob));
    memcpy(test_psram, blob.data, blob.size); memset(test_flash, 255, sizeof(test_flash));
    asset_store_info_t retained = {(uint32_t)blob.size, asset_read_u32(blob.data + 28), 5};
    asset_store_request_t request = {ASSET_STORE_SAVE, retained}; asset_pack_t pack;
    asset_flash_store_stage(&request); CHECK(test_flushes == 1);
    CHECK(!test_boot(&retained, &pack) && !pack.count);
    CHECK(strstr(test_output, "ASSET SAVED bytes=") && strstr(test_output, "erase_ms="));
    unsigned erases = test_erases, writes = test_writes;
    CHECK(!asset_flash_store_boot(test_psram, sizeof(test_psram), &retained, &pack));
    CHECK(strstr(test_output, "boot_window_closed") && test_erases == erases && test_writes == writes);
    CHECK(!test_boot(&retained, &pack) && test_erases == erases && test_writes == writes);
    memset(test_psram, 0, sizeof(test_psram));
    CHECK(test_boot(NULL, &pack) && pack.count == 1 && !memcmp(pack.data, blob.data, blob.size));
    CHECK(strstr(test_output, "ASSET STORE loaded") && test_erases == erases && test_writes == writes);
    ++request.pack.sequence; asset_flash_store_stage(&request);
    CHECK(!test_boot(&retained, &pack) && strstr(test_output, "retained_mismatch"));
    CHECK(test_erases == erases && test_writes == writes);
    request.pack = retained; asset_flash_store_stage(&request); test_fail_write = 1;
    CHECK(!test_boot(&retained, &pack) && strstr(test_output, "ASSET SAVE failed reason=write"));
    test_fail_write = 0; erases = test_erases; writes = test_writes;
    CHECK(!test_boot(NULL, &pack) && !pack.count && test_erases == erases && test_writes == writes);
    /* Neither successful nor failed boots leave an SDK handle/write window open. */
    CHECK(asset_flash_erase(NULL, 0, 4096) && asset_flash_write(NULL, 0, blob.data, 4));
    CHECK(test_erases == erases && test_writes == writes);
    asset_flash_store_stage(&request); vendor_specific_region_size = 0;
    CHECK(!test_boot(&retained, &pack) && strstr(test_output, "reason=layout") && test_erases == erases);
    vendor_specific_region_size = 0x140000;
    asset_flash_store_stage(&request); asset_flash_pending[16] ^= 1;
    CHECK(!test_boot(NULL, &pack) && strstr(test_output, "request_invalid") && test_erases == erases);
    asset_flash_store_stage(&request); CHECK(!test_boot(&retained, &pack));
    request = (asset_store_request_t){ASSET_STORE_ERASE, {0}};
    asset_flash_store_stage(&request);
    CHECK(!test_boot(NULL, &pack) && strstr(test_output, "ASSET ERASED"));
    CHECK(!test_boot(NULL, &pack) && !pack.count);
    CHECK(test_flushes && test_closes && test_reads);
    free(blob.data);
    puts("production flash boot PASS: save/load/erase, consume once, mismatch, invalid request, IO/layout failure, closed write guard");
    return 0;
}
