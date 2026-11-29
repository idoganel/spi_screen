#ifndef FLASH_STRESS_CORE_H
#define FLASH_STRESS_CORE_H
#include <stddef.h>
#include <stdint.h>
#define FLASH_STRESS_SECTOR 4096U
#define FLASH_STRESS_SECTORS 320U
#define FLASH_STRESS_ERASE_BUCKETS 129U
typedef struct {
    uint32_t count, maximum, bins[7];
    uint64_t total;
} flash_stress_hist_t;
typedef struct {
    void *context;
    int (*read)(void *, uint32_t, void *, size_t);
    int (*erase)(void *, uint32_t, size_t);
    int (*write)(void *, uint32_t, const void *, size_t);
    uint32_t (*us)(void *);
} flash_stress_io_t;
typedef struct {
    uint32_t passes, sectors, gap_ms, chunk, read_only;
} flash_stress_config_t;
typedef struct {
    flash_stress_config_t config;
    flash_stress_hist_t erase, write, read;
    uint32_t pass, sector, completed, verify_errors, xmem_errors, crc32;
    uint32_t running, stopped, invalidated, previous_us;
    uint64_t bytes, elapsed_us;
    uint32_t baseline[FLASH_STRESS_SECTORS];
    uint32_t erase_ms_bins[FLASH_STRESS_ERASE_BUCKETS];
} flash_stress_core_t;
void flash_stress_hist_add(flash_stress_hist_t *hist, uint32_t us);
uint32_t flash_stress_erase_percentile(const flash_stress_core_t *s, uint32_t percent);
uint8_t flash_stress_pattern(uint32_t pass, uint32_t sector, uint32_t offset);
/* begin/step are single-owner. Publish snapshots between steps for STATUS.
 * begin rejects busy/pending before IO; RW commits an invalid magic before erase.
 * step completes exactly one sector, plus a whole-region sweep at pass end. */
const char *flash_stress_begin(flash_stress_core_t *s, const flash_stress_config_t *config,
                             const flash_stress_io_t *io, uint8_t *buffer, int pending);
void flash_stress_step(flash_stress_core_t *s, const flash_stress_io_t *io, uint8_t *buffer, int stop);
void flash_stress_sample_time(flash_stress_core_t *s, const flash_stress_io_t *io);
int flash_stress_format(char *out, size_t size, const char *label, const flash_stress_core_t *s);
#endif
