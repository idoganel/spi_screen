#ifndef SYS_METRICS_H
#define SYS_METRICS_H
#include <stddef.h>
#include <stdint.h>
#define SYS_HIST_BINS 128U
typedef struct {
    uint32_t bins[SYS_HIST_BINS], count, maximum;
} sys_hist_t;
typedef struct { uint32_t previous; uint64_t total; } sys_counter_t;
uint64_t sys_counter_extend(sys_counter_t *counter, uint32_t now);
void sys_hist_add(sys_hist_t *hist, uint32_t us);
uint32_t sys_hist_percentile(const sys_hist_t *hist, unsigned percent);
#define SYS_FRAME_PERIOD_US 33333u
typedef struct { uint32_t count, over33; } sys_periods_t;
static inline void sys_period_add(sys_periods_t *periods, uint32_t us)
{
    ++periods->count;
    periods->over33 += us > SYS_FRAME_PERIOD_US;
}
typedef struct {
    uint32_t t, cpu_idle, frames, p50_us, p95_us, p99_us, max_us;
    uint32_t missed, gap_us, spi_pct, spi_bps, spi_errors, heap_min;
    uint32_t video_frames, video_p50_us, video_p95_us, video_p99_us, video_max_us;
    uint32_t decode_p50_us, decode_p95_us, decode_p99_us, decode_max_us;
    uint32_t late, dropped, underruns, min_ring, i2s_running, http_bytes;
    uint32_t over33, periods, idle_ticks;
} sys_line_t;
/* Returns zero on truncation; the caller must never emit a partial line. */
size_t sys_line_format(char *out, size_t capacity, const sys_line_t *s);
#endif
