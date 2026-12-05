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
typedef struct { uint32_t id, ticks; } sys_task_counter_t;
/* Match by task ID since the kernel can reorder its task list. */
uint32_t sys_task_delta(const sys_task_counter_t *previous, size_t count,
                        sys_task_counter_t current, int *known);
void sys_task_name(char *name);
void sys_hist_add(sys_hist_t *hist, uint32_t us);
uint32_t sys_hist_percentile(const sys_hist_t *hist, unsigned percent);
#define SYS_FRAME_PERIOD_US 33333u
/* A dropped frame at 30 fps: its period exceeds 1.5 frame periods, so the previous frame
 * stayed on screen for two slots. over33 alone is not a drop count: a video paced at exactly
 * 30 fps has periods jittering around 33,333 us, so about half land just above it (D9 board
 * matrix, 2026-11-27: B2 with 0 late frames counted ~70/149). Owner decision 2026-11-27. */
#define SYS_FRAME_DROP_US 50000u
#define SYS_FRAME_LONG_US 66667u
#define SYS_FRAME_HELD_US 100000u
static inline uint32_t sys_video_frame_stamp(uint32_t start_us, uint32_t now_us, int sent,
                                             uint32_t *latency_us)
{
    if (!sent) { return start_us + *latency_us; }
    /* A stall inside a pixel frame belongs to that period only. */
    uint32_t elapsed = now_us - start_us;
    if (elapsed <= SYS_FRAME_HELD_US) { *latency_us = elapsed; }
    return now_us;
}
typedef struct { uint32_t count, over33, over50; } sys_periods_t;
static inline void sys_period_add(sys_periods_t *periods, uint32_t us)
{
    ++periods->count;
    periods->over33 += us > SYS_FRAME_PERIOD_US;
    periods->over50 += us > SYS_FRAME_DROP_US;
}
/* 256 us bins in [16384, 81920), with an underflow and overflow bin. */
#define SYS_GAP_BINS 258u
typedef struct {
    uint32_t bins[SYS_GAP_BINS];
    sys_periods_t periods;
    uint32_t min, max, over66;
    uint64_t sum, sum_sq, held_us;
} sys_gaps_t;
void sys_gaps_add(sys_gaps_t *gaps, uint32_t us);
uint32_t sys_gaps_percentile(const sys_gaps_t *gaps, unsigned percent);
/* Integer floor of the population standard deviation. Zero on square-sum overflow. */
uint32_t sys_gaps_sd(const sys_gaps_t *gaps);
typedef struct {
    uint32_t t, cpu_idle, frames, p50_us, p95_us, p99_us, max_us;
    uint32_t missed, gap_us, spi_pct, spi_bps, spi_errors, heap_min;
    uint32_t video_frames, video_p50_us, video_p95_us, video_p99_us, video_max_us;
    uint32_t decode_p50_us, decode_p95_us, decode_p99_us, decode_max_us;
    uint32_t late, dropped, underruns, min_ring, i2s_running, http_bytes;
    uint32_t over33, periods, idle_ticks, over50, fan_rpm, fan_duty;
    uint32_t spi_bytes, spi_busy;
    uint32_t vgap_max_us, video_age_ms, erase_ms;
} sys_line_t;
typedef struct {
    uint32_t max_us, last_us;
    int playing;
} sys_video_stream_t;
static inline void sys_video_stream_frame(sys_video_stream_t *video, uint32_t stamp_us,
                                          uint32_t period_us)
{
    video->last_us = stamp_us;
    if (period_us > video->max_us) { video->max_us = period_us; }
}
void sys_video_stream_sample(sys_video_stream_t *video, uint32_t now_us, int periodic,
                             sys_line_t *line);
/* Returns zero on truncation; the caller must never emit a partial line. */
size_t sys_line_format(char *out, size_t capacity, const sys_line_t *s);
#endif
