#include "flash_stress_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static uint8_t test_flash[FLASH_STRESS_SECTORS * FLASH_STRESS_SECTOR], test_buffer[FLASH_STRESS_SECTOR];
static flash_stress_core_t test_state;
static uint32_t test_clock, test_erases, test_writes, test_reads;
static int test_bad_erase, test_flip, test_stale, test_misplace, test_fail, test_stop, test_no_invalidate;
static uint32_t test_us(void *ctx) { (void)ctx; return test_clock; }
static int test_read(void *ctx, uint32_t offset, void *data, size_t size)
{
    (void)ctx; CHECK(offset <= sizeof(test_flash) && size <= sizeof(test_flash) - offset);
    ++test_reads; test_clock += 30;
    if (test_fail) { return -1; }
    memcpy(data, test_flash + offset, size);
    if (test_flip && test_erases) { ((uint8_t *)data)[size - 1] ^= 1; }
    return 0;
}
static int test_erase(void *ctx, uint32_t offset, size_t size)
{
    (void)ctx; CHECK(size == FLASH_STRESS_SECTOR && offset % size == 0);
    CHECK(offset + size <= sizeof(test_flash));
    /* The P2 magic must already be invalid before the first erase. */
    if (!test_erases) { CHECK(!memcmp(test_flash, "\0\0\0\0", 4)); }
    ++test_erases; test_clock += 50000;
    memset(test_flash + offset, 255, size);
    if (test_bad_erase) { test_flash[offset + 10] = 0; }
    test_stop = 1;
    return 0;
}
static int test_write(void *ctx, uint32_t offset, const void *data, size_t size)
{
    (void)ctx; CHECK(offset <= sizeof(test_flash) && size <= sizeof(test_flash) - offset);
    ++test_writes; test_clock += 1000;
    if (test_fail) { return -1; }
    if (size == 4) { CHECK(offset == 0); if (!test_no_invalidate) { memcpy(test_flash, data, size); } return 0; }
    uint8_t *destination = test_flash + offset;
    if (test_misplace && offset >= FLASH_STRESS_SECTOR) { destination -= FLASH_STRESS_SECTOR; }
    if (test_stale && test_state.pass) {
        for (size_t i = 0; i < size; ++i) {
            destination[i] = flash_stress_pattern(test_state.pass - 1, offset / FLASH_STRESS_SECTOR,
                (offset % FLASH_STRESS_SECTOR) + (uint32_t)i);
        }
    } else { memcpy(destination, data, size); }
    return 0;
}
static const flash_stress_io_t test_io = {NULL, test_read, test_erase, test_write, test_us};
static void test_reset(void)
{
    memset(&test_state, 0, sizeof(test_state)); memset(test_flash, 0xaa, sizeof(test_flash));
    test_clock = UINT32_MAX - 500; test_erases = test_writes = test_reads = 0;
    test_bad_erase = test_flip = test_stale = test_misplace = test_fail = test_stop = test_no_invalidate = 0;
}
static void test_run(flash_stress_config_t config)
{
    CHECK(!flash_stress_begin(&test_state, &config, &test_io, test_buffer, 0));
    while (test_state.running) { flash_stress_step(&test_state, &test_io, test_buffer, 0); }
}
static uint32_t test_word(uint32_t pass, uint32_t sector, uint32_t offset)
{
    uint32_t word = 0;
    for (unsigned i = 0; i < 4; ++i) { word |= (uint32_t)flash_stress_pattern(pass, sector, offset + i) << (8 * i); }
    return word;
}
int main(void)
{
    for (uint32_t p = 0; p < 3; ++p) {
        for (uint32_t sector = 0; sector < FLASH_STRESS_SECTORS; ++sector) {
            for (uint32_t offset = 4; offset < FLASH_STRESS_SECTOR; offset += 4) {
                CHECK(test_word(p, sector, offset) != test_word(p + 1, sector, offset));
                CHECK(test_word(p, sector, offset) != test_word(p, sector + 1, offset));
                CHECK(test_word(p, sector, offset) != test_word(p, sector, offset + 4));
            }
        }
    }
    flash_stress_hist_t hist = {0};
    const uint32_t edges[] = {0, 999, 1000, 4999, 5000, 19999, 20000, 49999, 50000, 99999, 100000, 199999, 200000};
    uint64_t total = 0;
    for (unsigned i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i) { flash_stress_hist_add(&hist, edges[i]); total += edges[i]; }
    CHECK(hist.count == 13 && hist.total == total && hist.maximum == 200000);
    for (unsigned i = 0; i < 7; ++i) { CHECK(hist.bins[i] == (i == 6 ? 1U : 2U)); }
    CHECK(!flash_stress_erase_percentile(&test_state, 50));
    test_state.erase.count = 100;
    test_state.erase.maximum = 145500;
    test_state.erase_ms_bins[26] = 50;
    test_state.erase_ms_bins[40] = 49;
    test_state.erase_ms_bins[128] = 1;
    CHECK(flash_stress_erase_percentile(&test_state, 50) == 26999);
    CHECK(flash_stress_erase_percentile(&test_state, 99) == 40999);
    CHECK(flash_stress_erase_percentile(&test_state, 100) == 145500);
    flash_stress_config_t c = {2, 2, 0, 256, 0};
    test_reset();
    CHECK(!strcmp(flash_stress_begin(&test_state, &c, &test_io, test_buffer, 1), "handoff_pending"));
    CHECK(!test_reads && !test_writes && !test_erases);
    CHECK(!flash_stress_begin(&test_state, &c, &test_io, test_buffer, 0));
    CHECK(test_state.invalidated && !test_erases);
    CHECK(!strcmp(flash_stress_begin(&test_state, &c, &test_io, test_buffer, 0), "running"));
    flash_stress_step(&test_state, &test_io, test_buffer, 0);
    CHECK(test_stop && test_state.completed == 1 && test_erases == 1);
    flash_stress_step(&test_state, &test_io, test_buffer, test_stop);
    CHECK(!test_state.running && test_state.stopped && test_erases == 1);
    for (unsigned chunk = 256; chunk <= 4096; chunk *= 4) {
        c.chunk = chunk; test_reset(); test_run(c);
        CHECK(!test_state.verify_errors && !test_state.xmem_errors && test_state.pass == 2);
        CHECK(test_state.erase.count == 4 && test_state.write.count == 1 + 4 * 4096 / chunk);
        CHECK(test_state.erase.maximum == 50000 && test_state.write.maximum == 1000 && test_state.elapsed_us > 200000);
    }
    test_reset(); test_flip = 1; test_run(c); CHECK(test_state.verify_errors);
    test_reset(); test_bad_erase = 1; test_run(c); CHECK(test_state.verify_errors >= 4);
    test_reset(); test_stale = 1; test_run(c); CHECK(test_state.verify_errors);
    test_reset(); test_misplace = 1; test_run(c); CHECK(test_state.verify_errors);
    test_reset(); CHECK(!flash_stress_begin(&test_state, &c, &test_io, test_buffer, 0));
    /* Wrong-sector damage outside the requested range is caught by the full sweep. */
    test_flash[10 * FLASH_STRESS_SECTOR + 30] ^= 1;
    while (test_state.running) { flash_stress_step(&test_state, &test_io, test_buffer, 0); }
    CHECK(test_state.verify_errors >= 1);
    test_reset(); c.read_only = 1; test_run(c);
    CHECK(!test_writes && !test_erases && !test_state.invalidated && !test_state.verify_errors);
    test_reset(); CHECK(!flash_stress_begin(&test_state, &c, &test_io, test_buffer, 0));
    test_flash[100] ^= 1;
    while (test_state.running) { flash_stress_step(&test_state, &test_io, test_buffer, 0); }
    CHECK(test_state.verify_errors);
    test_reset(); test_fail = 1;
    CHECK(flash_stress_begin(&test_state, &c, &test_io, test_buffer, 0));
    CHECK(test_state.xmem_errors == 1 && !test_state.running);
    test_reset(); c.sectors = FLASH_STRESS_SECTORS + 1;
    CHECK(flash_stress_begin(&test_state, &c, &test_io, test_buffer, 0)); CHECK(!test_reads);
    test_reset(); c.sectors = 2; c.read_only = 0; test_no_invalidate = 1;
    CHECK(!strcmp(flash_stress_begin(&test_state, &c, &test_io, test_buffer, 0), "invalidate_verify"));
    CHECK(test_state.verify_errors == 1 && !test_state.running && !test_state.invalidated && !test_erases);
    char output[2048];
    CHECK(flash_stress_format(output, sizeof(output), "DONE", &test_state));
    CHECK(!strncmp(output, "FLASH STRESS DONE mode=", 23));
    CHECK(strstr(output, " verify_errors=") && strstr(output, " erase_avg_us=") && strstr(output, " elapsed_ms="));
    char *token = strtok(output + strlen("FLASH STRESS DONE "), " ");
    while (token) { CHECK(strchr(token, '=') && strchr(token, '=')[1]); token = strtok(NULL, " "); }
    CHECK(!flash_stress_format(output, 10, "DONE", &test_state));
    puts("flash stress core PASS: patterns, corruption, bounds, invalidation, STOP, histograms, READ, formatter");
    return 0;
}
