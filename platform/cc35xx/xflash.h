#ifndef XFLASH_H
#define XFLASH_H
#include "xflash_core.h"
typedef struct {
    uint32_t transactions, jobs, bytes_read, bytes_programmed, erases;
    uint32_t retries, failed, timeouts, guard_waits, guard_max_us, bounce_us, bounce_bytes;
} xflash_stats_t;
typedef struct {
    xflash_identity_t id;
    uint32_t hz, dma_tx, dma_rx;
    uint8_t sr[3];
} xflash_info_t;
typedef struct { uint32_t dtcm_kbs, psram_kbs, jobs, retries, failed, hz, bounce_us; } xflash_bench_t;
/* All APIs are blocking, task-context only. Buffers passed to read must be internal RAM.
 * read_any/program accept CPU-readable/writable memory; no external DMA pointers. */
void xflash_probe(void);
int xflash_info(xflash_info_t *info);
void xflash_stats(xflash_stats_t *stats);
int xflash_read(uint32_t address, void *dst, size_t bytes);
int xflash_read_any(uint32_t address, void *dst, size_t bytes);
int xflash_program(uint32_t address, const void *src, size_t bytes);
int xflash_erase(uint32_t address, uint32_t bytes);
int xflash_set_hz(uint32_t hz);
int xflash_sfdp(uint32_t address, void *dst, size_t bytes);
int xflash_benchmark(uint32_t bytes, uint32_t repeat, xflash_bench_t *result);
uint32_t xflash_us(void);
const char *xflash_error(int code);
/* X2: an upload or a streaming playback owns the external flash. While held, every XF
 * console command except STATUS answers `busy`, and the owner cannot start while the
 * XF BENCH task runs. Task context; -1 when the bench runs or the flash is already held. */
int xflash_exclusive_begin(void);
void xflash_exclusive_end(void);
int xflash_console_command(const char *line);
void xflash_console_help(void);
#endif
