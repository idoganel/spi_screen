#include "sys_metrics.h"
#include <ctype.h>
#include <stdio.h>

uint64_t sys_counter_extend(sys_counter_t *c, uint32_t now)
{
    c->total += (uint32_t)(now - c->previous);
    c->previous = now;
    return c->total;
}

uint32_t sys_task_delta(const sys_task_counter_t *previous, size_t count,
                        sys_task_counter_t current, int *known)
{
    for (size_t i = 0; i < count; ++i) {
        if (previous[i].id == current.id) {
            *known = 1;
            return current.ticks - previous[i].ticks;
        }
    }
    *known = 0;
    return current.ticks;
}

void sys_task_name(char *name)
{
    for (; *name; ++name) {
        if (isspace((unsigned char)*name) || *name == '=' || *name == ':') { *name = '_'; }
    }
}

void sys_hist_add(sys_hist_t *h, uint32_t us)
{
    unsigned bin = us / 1000U;
    if (bin >= SYS_HIST_BINS) { bin = SYS_HIST_BINS - 1; }
    ++h->bins[bin]; ++h->count;
    if (us > h->maximum) { h->maximum = us; }
}

uint32_t sys_hist_percentile(const sys_hist_t *h, unsigned percent)
{
    if (!h->count || !percent || percent > 100) { return 0; }
    uint32_t rank = (uint32_t)(((uint64_t)h->count * percent + 99) / 100), sum = 0;
    for (unsigned i = 0; i < SYS_HIST_BINS; ++i) {
        sum += h->bins[i];
        if (sum >= rank) {
            uint32_t upper = (i + 1) * 1000U;
            return i == SYS_HIST_BINS - 1 || upper > h->maximum ? h->maximum : upper;
        }
    }
    return h->maximum;
}

void sys_gaps_add(sys_gaps_t *g, uint32_t us)
{
    if (g->periods.count == UINT32_MAX) { return; }
    if (!g->periods.count || us < g->min) { g->min = us; }
    if (us > g->max) { g->max = us; }
    unsigned bucket = us >> 8;
    if (bucket < 64) { bucket = 0; }
    else if (bucket >= 320) { bucket = SYS_GAP_BINS - 1; }
    else { bucket -= 63; }
    ++g->bins[bucket];
    sys_period_add(&g->periods, us);
    g->over66 += us > SYS_FRAME_LONG_US;
    g->sum += us;
    if (us > SYS_FRAME_HELD_US) { g->held_us += us; }
    uint64_t square = (uint64_t)us * us;
    uint64_t sum = g->sum_sq + square;
    g->sum_sq = sum >= g->sum_sq ? sum : UINT64_MAX;
}

uint32_t sys_gaps_percentile(const sys_gaps_t *g, unsigned percent)
{
    if (!g->periods.count || !percent || percent > 100) { return 0; }
    uint32_t rank = (uint32_t)(((uint64_t)g->periods.count * percent + 99) / 100);
    for (unsigned i = 0; i < SYS_GAP_BINS - 1; ++i) {
        if (rank <= g->bins[i]) {
            uint32_t upper = (i + 64) * 256 - 1;
            return upper < g->max ? upper : g->max;
        }
        rank -= g->bins[i];
    }
    return g->max;
}

uint32_t sys_gaps_sd(const sys_gaps_t *g)
{
    uint32_t n = g->periods.count;
    if (!n || g->sum_sq == UINT64_MAX) { return 0; }
    uint32_t mean = (uint32_t)(g->sum / n), rem = (uint32_t)(g->sum - (uint64_t)mean * n);
    /* Sum (x - floor(mean))². Both subtractions fit by the sum-of-squares
     * inequality, even when expanding the doubled cross term would overflow. */
    uint64_t centered = g->sum_sq - mean * g->sum - (uint64_t)mean * rem;
    uint64_t variance = centered / n;
    /* Correct for the fraction discarded from the mean before flooring. */
    variance -= (centered - variance * n) * n < (uint64_t)rem * rem;
    uint32_t root = 0;
    for (uint32_t bit = UINT32_C(1) << 31; bit; bit >>= 1) {
        uint32_t next = root | bit;
        if ((uint64_t)next * next <= variance) { root = next; }
    }
    return root;
}

void sys_video_stream_sample(sys_video_stream_t *video, uint32_t now_us, int periodic,
                             sys_line_t *line)
{
    uint32_t age_us = now_us - video->last_us;
    /* A SKIP-only stamp can still be in the future. */
    line->video_age_ms = video->playing && age_us <= INT32_MAX ? age_us / 1000u : 0u;
    line->vgap_max_us = video->max_us;
    if (periodic) { video->max_us = 0; }
}

size_t sys_line_format(char *out, size_t capacity, const sys_line_t *s)
{
    uint32_t fps = s->t ? (uint32_t)((uint64_t)s->frames * 1000000U / s->t) : 0;
    uint32_t video_fps = s->t ? (uint32_t)((uint64_t)s->video_frames * 1000000U / s->t) : 0;
    int n = snprintf(out, capacity,
        "SYS t=%lu cpu_idle=%lu fps=%lu.%03lu p95_ms=%lu.%03lu spi_pct=%lu heap_min=%lu "
        "frames=%lu p50_us=%lu p99_us=%lu max_us=%lu missed=%lu gap_us=%lu spi_bps=%lu spi_errors=%lu "
        "video_frames=%lu video_p50_us=%lu video_p95_us=%lu video_p99_us=%lu video_max_us=%lu "
        "decode_p50_us=%lu decode_p95_us=%lu decode_p99_us=%lu decode_max_us=%lu "
        "late=%lu dropped=%lu underruns=%lu min_ring=%lu i2s_running=%lu http_bytes=%lu video_fps=%lu.%03lu "
        "over33=%lu periods=%lu idle_ticks=%lu over50=%lu fan_rpm=%lu fan_duty=%lu "
        "spi_bytes=%lu spi_busy=%lu vgap_max_us=%lu video_age_ms=%lu erase_ms=%lu\r\n",
        (unsigned long)s->t, (unsigned long)s->cpu_idle, (unsigned long)(fps / 1000), (unsigned long)(fps % 1000),
        (unsigned long)(s->p95_us / 1000), (unsigned long)(s->p95_us % 1000),
        (unsigned long)s->spi_pct, (unsigned long)s->heap_min, (unsigned long)s->frames,
        (unsigned long)s->p50_us, (unsigned long)s->p99_us, (unsigned long)s->max_us,
        (unsigned long)s->missed, (unsigned long)s->gap_us, (unsigned long)s->spi_bps, (unsigned long)s->spi_errors,
        (unsigned long)s->video_frames, (unsigned long)s->video_p50_us, (unsigned long)s->video_p95_us,
        (unsigned long)s->video_p99_us, (unsigned long)s->video_max_us, (unsigned long)s->decode_p50_us,
        (unsigned long)s->decode_p95_us, (unsigned long)s->decode_p99_us, (unsigned long)s->decode_max_us,
        (unsigned long)s->late, (unsigned long)s->dropped, (unsigned long)s->underruns,
        (unsigned long)s->min_ring, (unsigned long)s->i2s_running, (unsigned long)s->http_bytes,
        (unsigned long)(video_fps / 1000), (unsigned long)(video_fps % 1000),
        (unsigned long)s->over33, (unsigned long)s->periods, (unsigned long)s->idle_ticks,
        (unsigned long)s->over50, (unsigned long)s->fan_rpm, (unsigned long)s->fan_duty,
        (unsigned long)s->spi_bytes, (unsigned long)s->spi_busy,
        (unsigned long)s->vgap_max_us, (unsigned long)s->video_age_ms, (unsigned long)s->erase_ms);
    if (n < 0 || (size_t)n >= capacity) { if (capacity) { out[0] = 0; } return 0; }
    return (size_t)n;
}
