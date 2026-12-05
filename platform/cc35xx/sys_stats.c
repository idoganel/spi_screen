#include "sys_stats.h"
#include "sys_metrics.h"
#include "prof.h"
#include "bringup.h"
#include "audio_i2s.h"
#include "idle.h"
#include "asset_runtime.h"
#include "fan.h"
#include <FreeRTOS.h>
#include <task.h>
#include <queue.h>
#include <ti/drivers/dpl/HwiP.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#include <ti/devices/cc35xx/inc/hw_rtc.h>
#if CC35_SYS_TASKLOG
#include <ti/devices/cc35xx/inc/hw_systim.h>
#endif
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>

#ifndef CC35_SYS_TASKLOG
#define CC35_SYS_TASKLOG 0
#endif

#define SYS_TASKS 32U
#define SYS_RAM __attribute__((section(".internalRAM.bss.sys"), aligned(8)))
typedef struct { void *handle; uint32_t size, number; uint64_t base; } sys_task_t;
static sys_task_t sys_tasks[SYS_TASKS] SYS_RAM;
static TaskStatus_t sys_status[SYS_TASKS] SYS_RAM;
static char sys_names[SYS_TASKS][configMAX_TASK_NAME_LEN] SYS_RAM;
static uint32_t sys_registry_overflow;
enum { SYS_LOG_OFF, SYS_LOG_TASKS, SYS_LOG_SCAN };
#define SYS_LOG_MODE_SHIFT 16U
#if CC35_SYS_TASKLOG
#if configUSE_TRACE_FACILITY != 1
#error CC35_SYS_TASKLOG requires the FreeRTOS trace facility
#endif
static unsigned sys_log_mode;
static uint32_t sys_tasklog_fallbacks;
#endif
static StackType_t sys_stack[4096 / sizeof(StackType_t)] SYS_RAM;
static StaticTask_t sys_task_state SYS_RAM;
static StaticQueue_t sys_request_state, sys_reply_state;
static uint8_t sys_request_storage[sizeof(unsigned)], sys_reply_storage[1];
static QueueHandle_t sys_requests, sys_replies;
static char sys_text[1024] SYS_RAM;
static sys_hist_t sys_refresh_hist SYS_RAM, sys_video_hist SYS_RAM, sys_decode_hist SYS_RAM;
static uint64_t sys_origin, sys_cpu_origin, sys_spi_ticks, sys_spi_start, sys_spi_bytes;
static uint32_t sys_spi_pending, sys_spi_errors, sys_http_bytes, sys_last_refresh, sys_gap, sys_missed;
static uint32_t sys_idle_origin, sys_period, sys_log_at, sys_late, sys_dropped;
static uint32_t sys_pool_total, sys_pool_free, sys_pool_high, sys_pool_frag;
static uint32_t sys_pool_at;
static uint32_t sys_audio_underruns, sys_audio_min;
static int sys_have_refresh;
static int sys_continuous_refresh;
static sys_periods_t sys_frame_periods;
static sys_video_stream_t sys_video_stream SYS_RAM;
#if CC35_OTA_INSTALL
static struct {
    uint64_t total_us;
    uint32_t start_us, count_from_us;
    int active;
} sys_erase SYS_RAM;
#endif
static TickType_t sys_fan_at;
#define SYS_TIMELINE_ITEMS 65536U
static struct {
#if CC35_BENCH_TRACE
    uint64_t records[SYS_TIMELINE_ITEMS];
#endif
    union { sys_gaps_t stats; uint8_t reserve[ASSET_PSRAM_GAPS_RESERVE]; } gaps;
} sys_bench __attribute__((section(".bench_psram"), aligned(32)));
_Static_assert(((sizeof(sys_gaps_t) + 31u) & ~31u) == ASSET_PSRAM_GAPS_RESERVE,
               "Histogram reservation is rounded to 32 bytes");
_Static_assert(sizeof(sys_bench) == ASSET_PSRAM_BENCH_RESERVE, "Benchmark PSRAM reservation");
static uint32_t sys_play_start, sys_play_end;

uint32_t sys_stats_now_us(void)
{
    return HWREG(RTC_BASE + RTC_O_TIME1U);
}

#if CC35_BENCH_TRACE
static uint32_t sys_timeline_written, sys_timeline_enabled;

/* Call with IRQs masked so task and I2S callback producers share one order. */
static void sys_timeline_store(unsigned type, uint32_t value, uint32_t stamp_us)
{
    if (!sys_timeline_enabled) { return; }
    if (value > 0xffffffu) { value = 0xffffffu; }
    uint32_t packed = (value << 8) | type;
    uint64_t *slot = &sys_bench.records[sys_timeline_written++ & (SYS_TIMELINE_ITEMS - 1u)];
    /* TI Clang splits a C uint64_t assignment into two stores here. */
    __asm volatile("strd %1, %2, [%0]" : : "r"(slot), "r"(stamp_us), "r"(packed) : "memory");
}

static void sys_timeline_store_now(unsigned type, uint32_t value)
{
    if (sys_timeline_enabled) { sys_timeline_store(type, value, sys_stats_now_us()); }
}

void sys_timeline_event(unsigned type, uint32_t value)
{
    uintptr_t key = HwiP_disable();
    sys_timeline_store_now(type, value);
    HwiP_restore(key);
}
#endif

#if CC35_OTA_INSTALL
void sys_stats_erase_begin(void)
{
    uintptr_t key = HwiP_disable();
    uint32_t now = sys_stats_now_us();
    sys_erase.start_us = now;
    sys_erase.count_from_us = now;
    sys_erase.active = 1;
#if CC35_BENCH_TRACE
    sys_timeline_store(SYS_TIMELINE_ERASE_START, 0, now);
#endif
    HwiP_restore(key);
}

void sys_stats_erase_end(void)
{
    uintptr_t key = HwiP_disable();
    uint32_t now = sys_stats_now_us();
    sys_erase.total_us += (uint32_t)(now - sys_erase.count_from_us);
    sys_erase.active = 0;
#if CC35_BENCH_TRACE
    sys_timeline_store(SYS_TIMELINE_ERASE_END, (now - sys_erase.start_us) / 1000u, now);
#endif
    HwiP_restore(key);
}
#endif

static uint32_t sys_stats_elapsed_ms(void)
{
    return (uint32_t)((prof_runtime_ticks() - sys_origin) / 125);
}

void sys_stats_play_begin(void)
{
    /* Only the console's playback path uses this histogram. No IRQ mask
     * is needed, and NOINIT avoids clearing PSRAM on every boot. */
    memset(&sys_bench.gaps.stats, 0, sizeof(sys_bench.gaps.stats));
    sys_play_start = sys_stats_elapsed_ms();
    taskENTER_CRITICAL();
    sys_video_stream.last_us = sys_stats_now_us();
    sys_video_stream.playing = 1;
    taskEXIT_CRITICAL();
}

void sys_stats_play_end(void)
{
    sys_play_end = sys_stats_elapsed_ms();
    taskENTER_CRITICAL();
    sys_video_stream.playing = 0;
    taskEXIT_CRITICAL();
}

void sys_stats_play_format(char *out, size_t capacity)
{
    const sys_gaps_t *g = &sys_bench.gaps.stats;
    const sys_periods_t *p = &g->periods;
    snprintf(out, capacity, " over33=%lu periods=%lu over50=%lu gap_us_min=%lu gap_us_avg=%lu"
        " gap_us_p50=%lu gap_us_p95=%lu gap_us_p99=%lu gap_us_max=%lu gap_us_sd=%lu over66=%lu"
        " gap_sq_overflow=%u play_t_ms=%lu/%lu held_ms=%llu\r\n",
        (unsigned long)p->over33, (unsigned long)p->count, (unsigned long)p->over50,
        (unsigned long)g->min, (unsigned long)(p->count ? g->sum / p->count : 0),
        (unsigned long)sys_gaps_percentile(g, 50), (unsigned long)sys_gaps_percentile(g, 95),
        (unsigned long)sys_gaps_percentile(g, 99), (unsigned long)g->max,
        (unsigned long)sys_gaps_sd(g), (unsigned long)g->over66, (unsigned)(g->sum_sq == UINT64_MAX),
        (unsigned long)sys_play_start, (unsigned long)sys_play_end,
        (unsigned long long)(g->held_us / 1000u));
}

#if CC35_BENCH_TRACE
static size_t sys_timeline_varint(uint8_t *out, uint32_t value)
{
    size_t n = 0;
    while (value >= 128u) {
        out[n++] = (uint8_t)(value | 128u);
        value >>= 7;
    }
    out[n++] = (uint8_t)value;
    return n;
}

static void sys_timeline_base64(char *out, uint8_t *data, size_t n)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    data[n] = data[n + 1] = 0;
    for (size_t i = 0; i < n; i += 3) {
        unsigned a = data[i], b = data[i + 1], c = data[i + 2];
        *out++ = alphabet[a >> 2];
        *out++ = alphabet[((a & 3u) << 4) | (b >> 4)];
        *out++ = alphabet[((b & 15u) << 2) | (c >> 6)];
        *out++ = alphabet[c & 63u];
    }
    if (n % 3) { out[-1] = '='; }
    if (n % 3 == 1) { out[-2] = '='; }
    memcpy(out, "\r\n", 3);
}

static void sys_timeline_dump(uint32_t written)
{
    /* Fit each line in one UART staging buffer, even with maximum varints. */
    enum { batch = 16, bytes = batch * 9 };
    char line[4 * ((bytes + 2) / 3) + 40];
    uint8_t data[bytes + 2];
    uint32_t retained = written < SYS_TIMELINE_ITEMS ? written : SYS_TIMELINE_ITEMS;
    uint32_t first = written - retained;
    uint32_t prev = retained ? (uint32_t)sys_bench.records[first & (SYS_TIMELINE_ITEMS - 1u)] : 0;
    snprintf(line, sizeof(line), "TRACE BEGIN us=%lu written=%lu retained=%lu order=stamp\r\n",
        (unsigned long)prev, (unsigned long)written, (unsigned long)retained);
    cc35_console_write(line);
    for (uint32_t i = 0; i < retained;) {
        uint32_t at = i;
        size_t n = 0;
        for (unsigned j = 0; j < batch && i < retained; ++j, ++i) {
            uint64_t item = sys_bench.records[(first + i) & (SYS_TIMELINE_ITEMS - 1u)];
            uint32_t now = (uint32_t)item, packed = (uint32_t)(item >> 32);
            n += sys_timeline_varint(data + n, now - prev);
            /* Keep the old 24-bit value at bits 3..26 and extend the type at bit 27. */
            uint32_t wire = ((packed >> 8) << 3) | (packed & 7u) | ((packed & 8u) << 24);
            n += sys_timeline_varint(data + n, wire);
            prev = now;
        }
        int prefix = snprintf(line, sizeof(line), "TRACE DATA %lu %08lx ",
            (unsigned long)at, (unsigned long)asset_crc32(data, n));
        sys_timeline_base64(line + prefix, data, n);
        cc35_console_write(line);
    }
    cc35_console_write("TRACE END\r\n");
}
#endif

int sys_timeline_command(const char *line)
{
    if (strncmp(line, "TRACE", 5) || (line[5] && line[5] != ' ')) { return 0; }
#if CC35_BENCH_TRACE
    enum { off, on, reset, dump };
    const char *const commands[] = {"OFF", "ON", "RESET", "DUMP"};
    const char *arg = line + 5 + (line[5] == ' ');
    unsigned action = 0;
    while (action <= dump && strcmp(arg, commands[action])) { ++action; }
    if (action > dump) {
        cc35_console_write("ERROR TRACE ON|OFF|RESET|DUMP\r\n");
        return 1;
    }
    uintptr_t key = HwiP_disable();
    if (action == reset) { sys_timeline_written = 0; }
    else { sys_timeline_enabled = action == on; }
    uint32_t written = sys_timeline_written;
    HwiP_restore(key);
    if (action == dump) { sys_timeline_dump(written); }
    else { cc35_console_write("TRACE OK\r\n"); }
#else
    cc35_console_write("TRACE ERROR disabled\r\n");
#endif
    return 1;
}

#if CC35_FLASH_RADIO_TEST
void sys_stats_health(sys_stats_health_t *out)
{
    uintptr_t key = HwiP_disable();
    *out = (sys_stats_health_t){sys_refresh_hist.count + sys_video_hist.count, sys_spi_errors, sys_gap, sys_missed};
    HwiP_restore(key);
}
#endif

void sys_stats_task_create(void *task, uint32_t bytes)
{
    uintptr_t key = HwiP_disable();
    for (unsigned i = 0; i < SYS_TASKS; ++i) {
        if (sys_tasks[i].handle == task || !sys_tasks[i].handle) {
            sys_tasks[i] = (sys_task_t){task, bytes, 0, 0};
            HwiP_restore(key); return;
        }
    }
    ++sys_registry_overflow;
    HwiP_restore(key);
}

void sys_stats_task_delete(void *task)
{
    /* FreeRTOS calls this inside its critical section, before freeing the TCB. */
    for (unsigned i = 0; i < SYS_TASKS; ++i) {
        if (sys_tasks[i].handle == task) {
            sys_tasks[i].handle = NULL;
            break;
        }
    }
}

void sys_stats_refresh(uint32_t us, uint32_t now_us)
{
    uintptr_t key = HwiP_disable();
    sys_hist_add(&sys_refresh_hist, us);
    if (us > 16000) { ++sys_missed; }
    uint32_t gap = now_us - sys_last_refresh;
    if (sys_have_refresh && gap > sys_gap) { sys_gap = gap; }
    if (sys_continuous_refresh) { sys_period_add(&sys_frame_periods, gap); }
    sys_last_refresh = now_us; sys_have_refresh = 1;
    sys_continuous_refresh = 1;
    HwiP_restore(key);
}

void sys_stats_refresh_pause(void)
{
    uintptr_t key = HwiP_disable();
    sys_continuous_refresh = 0;
    HwiP_restore(key);
}

void sys_stats_video(uint32_t frame_us, uint32_t decode_us, uint32_t late, uint32_t dropped,
                     uint32_t stamp_us, uint32_t period_us)
{
    uintptr_t key = HwiP_disable();
#if CC35_BENCH_TRACE
    sys_timeline_store(late ? SYS_TIMELINE_LATE_FRAME : SYS_TIMELINE_FRAME, period_us, stamp_us);
#endif
    sys_video_stream_frame(&sys_video_stream, stamp_us, period_us);
    sys_hist_add(&sys_video_hist, frame_us); sys_hist_add(&sys_decode_hist, decode_us);
    sys_late += late; sys_dropped += dropped;
    if (period_us) { sys_period_add(&sys_frame_periods, period_us); }
    HwiP_restore(key);
    if (period_us) { sys_gaps_add(&sys_bench.gaps.stats, period_us); }
}

void sys_stats_pool(uint32_t total, uint32_t free_bytes, uint32_t high, uint32_t frag)
{
    taskENTER_CRITICAL();
    sys_pool_total = total; sys_pool_free = free_bytes; sys_pool_high = high; sys_pool_frag = frag;
    sys_pool_at = (uint32_t)xTaskGetTickCount();
    taskEXIT_CRITICAL();
}

void sys_stats_spi_begin(uint32_t bytes)
{
    uintptr_t key = HwiP_disable();
    sys_spi_start = prof_runtime_ticks(); sys_spi_pending = bytes;
    HwiP_restore(key);
    sys_trace(SYS_TRACE_DMA, 1);
}
void sys_stats_spi_end(int success)
{
    uintptr_t key = HwiP_disable();
    if (sys_spi_pending) {
        sys_spi_ticks += prof_runtime_ticks() - sys_spi_start;
        if (success) { sys_spi_bytes += sys_spi_pending; }
        sys_spi_pending = 0;
    }
    HwiP_restore(key);
    sys_trace(SYS_TRACE_DMA, 0);
}
void sys_stats_spi_error(void)
{
    uintptr_t key = HwiP_disable(); ++sys_spi_errors; HwiP_restore(key);
}
void sys_stats_http(uint32_t bytes)
{
    uintptr_t key = HwiP_disable();
    sys_http_bytes += bytes;
#if CC35_BENCH_TRACE
    sys_timeline_store_now(SYS_TIMELINE_HTTP, bytes);
#endif
    HwiP_restore(key);
}
void sys_stats_audio(uint32_t underruns, uint32_t fill)
{
    uintptr_t key = HwiP_disable();
    sys_audio_underruns += underruns;
#if CC35_BENCH_TRACE
    if (underruns) { sys_timeline_store_now(SYS_TIMELINE_AUDIO, underruns); }
#endif
    if (fill < sys_audio_min) { sys_audio_min = fill; }
    HwiP_restore(key);
}

static void sys_copy_names(UBaseType_t n)
{
    /* TCBs can be freed as soon as the scheduler resumes. */
    for (UBaseType_t i = 0; i < n; ++i) {
        memcpy(sys_names[i], sys_status[i].pcTaskName, configMAX_TASK_NAME_LEN);
    }
}

static UBaseType_t sys_snapshot(uint64_t *now)
{
    /* The command snapshot scans stack high-water marks, like LOG tasks=scan. */
    vTaskSuspendAll();
    UBaseType_t n = uxTaskGetSystemState(sys_status, SYS_TASKS, now);
    sys_copy_names(n);
    (void)xTaskResumeAll();
    return n;
}

static void sys_reset(void)
{
    uint64_t now;
    UBaseType_t n = sys_snapshot(&now);
    if (!n) { cc35_console_write("ERROR SYS task snapshot capacity\r\n"); return; }
    taskENTER_CRITICAL();
    sys_cpu_origin = now;
    for (unsigned j = 0; j < SYS_TASKS; ++j) {
        sys_tasks[j].base = 0; sys_tasks[j].number = 0;
        for (UBaseType_t i = 0; i < n; ++i) {
            if (sys_tasks[j].handle == sys_status[i].xHandle) {
                sys_tasks[j].base = sys_status[i].ulRunTimeCounter;
                sys_tasks[j].number = sys_status[i].xTaskNumber;
            }
        }
    }
    memset(&sys_refresh_hist, 0, sizeof(sys_refresh_hist));
    memset(&sys_video_hist, 0, sizeof(sys_video_hist));
    memset(&sys_decode_hist, 0, sizeof(sys_decode_hist));
    sys_origin = prof_runtime_ticks(); sys_spi_ticks = sys_spi_bytes = 0;
    if (sys_spi_pending) { sys_spi_start = sys_origin; }
    sys_spi_errors = sys_http_bytes = sys_missed = sys_gap = sys_late = sys_dropped = 0;
#if CC35_OTA_INSTALL
    sys_erase.total_us = 0;
    if (sys_erase.active) { sys_erase.count_from_us = sys_stats_now_us(); }
#endif
    sys_audio_underruns = 0; sys_audio_min = AUDIO_I2S_RING;
    sys_have_refresh = sys_continuous_refresh = 0; sys_idle_origin = cc35_idle_ticks();
    sys_frame_periods = (sys_periods_t){0};
    sys_fan_at = xTaskGetTickCount();
    fan_stats_reset();
    taskEXIT_CRITICAL();
    cc35_console_write("SYS RESET OK\r\n");
}

static void sys_cpu(void)
{
    uint64_t now;
    UBaseType_t n = sys_snapshot(&now);
    if (!n) { cc35_console_write("ERROR SYS task snapshot capacity\r\n"); return; }
    uint64_t wall = now - sys_cpu_origin, accounted = 0;
    for (UBaseType_t i = 0; i < n; ++i) {
        uint64_t base = 0;
        for (unsigned j = 0; j < SYS_TASKS; ++j) {
            if (sys_tasks[j].handle == sys_status[i].xHandle && sys_tasks[j].number == sys_status[i].xTaskNumber) {
                base = sys_tasks[j].base; break;
            }
        }
        uint64_t used = sys_status[i].ulRunTimeCounter - base;
        uint32_t pct = wall ? (uint32_t)(used * 10000 / wall) : 0;
        accounted += used;
        sys_task_name(sys_names[i]);
        snprintf(sys_text, sizeof(sys_text), "SYS CPU task=%s id=%lu pct=%lu.%02lu runtime_us=%llu\r\n",
            sys_names[i], (unsigned long)sys_status[i].xTaskNumber,
            (unsigned long)(pct / 100), (unsigned long)(pct % 100), (unsigned long long)(used * 8));
        cc35_console_write(sys_text);
    }
    uint32_t ms = sys_stats_elapsed_ms();
    uint32_t idle = ms ? (uint32_t)((uint64_t)(cc35_idle_ticks() - sys_idle_origin) * 100 / ms) : 0;
    snprintf(sys_text, sizeof(sys_text), "SYS CPU window_ms=%llu other_pct=unavailable unaccounted_us=%llu registry_overflow=%lu idle_pct=%lu"
#if CC35_SYS_TASKLOG
        " tasklog_fallbacks=%lu"
#endif
        "\r\n",
        (unsigned long long)(wall * 8 / 1000), (unsigned long long)(wall > accounted ? (wall - accounted) * 8 : 0),
        (unsigned long)sys_registry_overflow, (unsigned long)(idle > 100 ? 100 : idle)
#if CC35_SYS_TASKLOG
        , (unsigned long)sys_tasklog_fallbacks
#endif
        );
    cc35_console_write(sys_text);
}

extern unsigned char st7789_dtcm_begin[], st7789_dtcm_end[], st7789_dtcm_alloc_end[];
extern unsigned char st7789_dmem_begin[], st7789_dmem_end[], st7789_dmem_alloc_end[];
extern unsigned char sys_psram_begin[], sys_psram_end[], sys_psram_reserved[];
#if CC35_WIFI
extern unsigned char wifi_dmem_alloc_end[];
#endif
static void sys_mem(void)
{
    uintptr_t dmem_end = (uintptr_t)st7789_dmem_alloc_end;
#if CC35_WIFI
    if ((uintptr_t)wifi_dmem_alloc_end > dmem_end) { dmem_end = (uintptr_t)wifi_dmem_alloc_end; }
#endif
    snprintf(sys_text, sizeof(sys_text), "SYS MEM DTCM static=%lu size=%lu DMEM static=%lu size=%lu PSRAM static=%lu size=%lu heap_free=%lu heap_min=%lu\r\n",
        (unsigned long)((uintptr_t)st7789_dtcm_alloc_end - (uintptr_t)st7789_dtcm_begin),
        (unsigned long)((uintptr_t)st7789_dtcm_end - (uintptr_t)st7789_dtcm_begin),
        (unsigned long)(dmem_end - (uintptr_t)st7789_dmem_begin),
        (unsigned long)((uintptr_t)st7789_dmem_end - (uintptr_t)st7789_dmem_begin),
        (unsigned long)(uintptr_t)sys_psram_reserved,
        (unsigned long)((uintptr_t)sys_psram_end - (uintptr_t)sys_psram_begin),
        (unsigned long)xPortGetFreeHeapSize(), (unsigned long)xPortGetMinimumEverFreeHeapSize());
    cc35_console_write(sys_text);
    taskENTER_CRITICAL();
    uint32_t total = sys_pool_total, free_bytes = sys_pool_free, high = sys_pool_high, frag = sys_pool_frag;
    taskEXIT_CRITICAL();
    snprintf(sys_text, sizeof(sys_text), "SYS MEM pool_total=%lu pool_used=%lu pool_high=%lu pool_frag_pct=%lu cache_age_ms=%lu\r\n",
        (unsigned long)total, (unsigned long)(total - free_bytes), (unsigned long)high, (unsigned long)frag,
        (unsigned long)((uint32_t)xTaskGetTickCount() - sys_pool_at));
    cc35_console_write(sys_text);
    snprintf(sys_text, sizeof(sys_text), "SYS MEM draw_pair_DTCM=32640 draw_pair_DMEM=32640 SPI_stage_rx_DMEM=32768 asset_frames_DMEM=86400 audio_ring_DMEM=4096 pack_PSRAM=%u retained_header_PSRAM=64 trace_PSRAM=%u\r\n",
        ASSET_PSRAM_CAPACITY, ASSET_PSRAM_BENCH_RESERVE);
    cc35_console_write(sys_text);
    uint64_t now;
    UBaseType_t n = sys_snapshot(&now);
    if (!n) { cc35_console_write("ERROR SYS task snapshot capacity\r\n"); }
    for (UBaseType_t i = 0; i < n; ++i) {
        uint32_t size = 0;
        for (unsigned j = 0; j < SYS_TASKS; ++j) {
            if (sys_tasks[j].handle == sys_status[i].xHandle) { size = sys_tasks[j].size; break; }
        }
        sys_task_name(sys_names[i]);
        snprintf(sys_text, sizeof(sys_text), "SYS MEM task=%s stack_free_min=%lu/%lu\r\n", sys_names[i],
            (unsigned long)(sys_status[i].usStackHighWaterMark * sizeof(StackType_t)), (unsigned long)size);
        cc35_console_write(sys_text);
    }
    cc35_console_write("SYS MEM END\r\n");
}

#if CC35_SYS_TASKLOG
#define SYS_TASKNAMES_EVERY 20U
static sys_task_counter_t sys_task_previous[SYS_TASKS] SYS_RAM;
static UBaseType_t sys_task_count;
static uint32_t sys_tasknames_age, sys_susp_max_us;
static uint64_t sys_task_at;

static UBaseType_t sys_tasklog_snapshot(uint64_t *now, uint32_t *susp_us)
{
    UBaseType_t n = 0;
    int scan = sys_log_mode == SYS_LOG_SCAN;
    /* SysTick's software tick count freezes here. The hardware timers keep running. */
    int dwt = prof_source() == 1 && prof_hz() != 0;
    vTaskSuspendAll();
    uint32_t start = dwt ? prof_cycles() : HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
    if (!scan) {
        /* This single-core kernel only creates/deletes tasks in task context. */
        for (unsigned i = 0; i < SYS_TASKS; ++i) {
            if (sys_tasks[i].handle) {
                vTaskGetInfo(sys_tasks[i].handle, &sys_status[n++], pdFALSE, eInvalid);
            }
        }
        scan = n != uxTaskGetNumberOfTasks();
        if (scan) { ++sys_tasklog_fallbacks; }
        else { *now = prof_runtime_ticks(); }
    }
    if (scan) {
        UBaseType_t count = uxTaskGetSystemState(sys_status, SYS_TASKS, now);
        n = 0;
        /* The SDK still enumerates self-deleted tasks until Idle frees them. */
        for (UBaseType_t i = 0; i < count; ++i) {
            if (sys_status[i].eCurrentState == eDeleted) { continue; }
            if (n != i) { sys_status[n] = sys_status[i]; }
            ++n;
        }
    }
    sys_copy_names(n);
    uint32_t end = dwt ? prof_cycles() : HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
    (void)xTaskResumeAll();
    *susp_us = dwt ? prof_cycles_to_us(end - start) : end - start;
    return n;
}

static int sys_tasknames_line(UBaseType_t n)
{
    size_t len = sizeof("SYS TASKNAMES") - 1;
    memcpy(sys_text, "SYS TASKNAMES", len);
    for (UBaseType_t i = 0; i < n; ++i) {
        sys_task_name(sys_names[i]);
        int w = snprintf(sys_text + len, sizeof(sys_text) - len, " %lu=%s",
            (unsigned long)sys_status[i].xTaskNumber, sys_names[i]);
        if (w < 0 || (size_t)w >= sizeof(sys_text) - len - 2) { return 0; }
        len += (size_t)w;
    }
    memcpy(sys_text + len, "\r\n", 3);
    cc35_console_write(sys_text);
    return 1;
}

static void sys_tasks_line(void)
{
    uint64_t now = 0;
    uint32_t susp_us;
    UBaseType_t n = sys_tasklog_snapshot(&now, &susp_us);
    if (susp_us > sys_susp_max_us) { sys_susp_max_us = susp_us; }
    if (!n) { return; }

    sys_task_counter_t next[SYS_TASKS];
    int changed = n != sys_task_count;
    for (UBaseType_t i = 0; i < n; ++i) {
        next[i] = (sys_task_counter_t){sys_status[i].xTaskNumber, (uint32_t)sys_status[i].ulRunTimeCounter};
        int known;
        sys_status[i].ulRunTimeCounter = sys_task_delta(sys_task_previous, sys_task_count, next[i], &known);
        changed |= !known;
    }
    if (changed || ++sys_tasknames_age >= SYS_TASKNAMES_EVERY) {
        sys_tasknames_age = SYS_TASKNAMES_EVERY;
        if (!sys_tasknames_line(n)) { return; }
        sys_tasknames_age = 0;
    }
    uint64_t dt = sys_task_count ? now - sys_task_at : 0;
    sys_task_count = n;
    sys_task_at = now;
    memcpy(sys_task_previous, next, n * sizeof(next[0]));
    if (!dt || dt > UINT32_MAX) { return; }

    size_t len = (size_t)snprintf(sys_text, sizeof(sys_text),
        "SYS TASKS t=%lu dt=%lu susp_us=%lu susp_max_us=%lu",
        (unsigned long)((now - sys_origin) / 125), (unsigned long)dt,
        (unsigned long)susp_us, (unsigned long)sys_susp_max_us);
    for (UBaseType_t i = 0; i < n; ++i) {
        int w = snprintf(sys_text + len, sizeof(sys_text) - len, " %lu=%lu",
            (unsigned long)sys_status[i].xTaskNumber, (unsigned long)(uint32_t)sys_status[i].ulRunTimeCounter);
        if (w < 0 || (size_t)w >= sizeof(sys_text) - len - 2) { return; }
        len += (size_t)w;
    }
    memcpy(sys_text + len, "\r\n", 3);
    cc35_console_write(sys_text);
}
#endif

static void sys_stats_line(int periodic)
{
    sys_line_t s = {0};
    taskENTER_CRITICAL();
    uint64_t now = prof_runtime_ticks(), wall = now - sys_origin;
    uint64_t spi = sys_spi_ticks + (sys_spi_pending ? now - sys_spi_start : 0);
    s.t = (uint32_t)(wall / 125);
    s.idle_ticks = cc35_idle_ticks() - sys_idle_origin;
    s.cpu_idle = s.t ? (uint32_t)((uint64_t)s.idle_ticks * 100 / s.t) : 0;
    if (s.cpu_idle > 100) { s.cpu_idle = 100; }
    s.frames = sys_refresh_hist.count;
    s.p50_us = sys_hist_percentile(&sys_refresh_hist, 50);
    s.p95_us = sys_hist_percentile(&sys_refresh_hist, 95);
    s.p99_us = sys_hist_percentile(&sys_refresh_hist, 99); s.max_us = sys_refresh_hist.maximum;
    s.missed = sys_missed; s.gap_us = sys_gap;
    s.spi_pct = wall ? (uint32_t)(spi * 100 / wall) : 0;
    s.spi_bps = wall ? (uint32_t)(sys_spi_bytes * 125000 / wall) : 0;
    s.spi_bytes = (uint32_t)sys_spi_bytes;
    s.spi_busy = (uint32_t)spi;
    s.spi_errors = sys_spi_errors; s.http_bytes = sys_http_bytes;
    s.video_frames = sys_video_hist.count;
    s.video_p50_us = sys_hist_percentile(&sys_video_hist, 50);
    s.video_p95_us = sys_hist_percentile(&sys_video_hist, 95);
    s.video_p99_us = sys_hist_percentile(&sys_video_hist, 99); s.video_max_us = sys_video_hist.maximum;
    s.decode_p50_us = sys_hist_percentile(&sys_decode_hist, 50);
    s.decode_p95_us = sys_hist_percentile(&sys_decode_hist, 95);
    s.decode_p99_us = sys_hist_percentile(&sys_decode_hist, 99); s.decode_max_us = sys_decode_hist.maximum;
    s.late = sys_late; s.dropped = sys_dropped;
    s.underruns = sys_audio_underruns; s.min_ring = sys_audio_min;
    s.over33 = sys_frame_periods.over33; s.periods = sys_frame_periods.count;
    s.over50 = sys_frame_periods.over50;
    sys_video_stream_sample(&sys_video_stream, sys_video_stream.playing ? sys_stats_now_us() : 0u,
                            periodic, &s);
#if CC35_OTA_INSTALL
    s.erase_ms = (uint32_t)(sys_erase.total_us / 1000u);
#endif
    taskEXIT_CRITICAL();
    audio_i2s_stats_t audio; audio_i2s_stats(&audio);
    s.i2s_running = audio.running; s.heap_min = (uint32_t)xPortGetMinimumEverFreeHeapSize();
    fan_stream_status(&s.fan_rpm, &s.fan_duty);
    if (sys_line_format(sys_text, sizeof(sys_text), &s)) { cc35_console_write(sys_text); }
}

#if LV_TRACE
#define SYS_TRACE_ITEMS 2048U
typedef struct { uint32_t tick; uint8_t tag, begin; uint16_t reserved; } sys_trace_item_t;
static sys_trace_item_t sys_trace_ring[SYS_TRACE_ITEMS] SYS_RAM;
static uint32_t sys_trace_written;
static int sys_trace_enabled;
static uint32_t sys_trace_at;
void sys_trace(unsigned tag, unsigned begin)
{
    uintptr_t key = HwiP_disable();
    if (sys_trace_enabled) {
        sys_trace_ring[sys_trace_written++ % SYS_TRACE_ITEMS] =
            (sys_trace_item_t){(uint32_t)prof_runtime_ticks(), (uint8_t)tag, (uint8_t)begin, 0};
    }
    HwiP_restore(key);
}
static void sys_trace_control(unsigned action)
{
    taskENTER_CRITICAL();
    sys_trace_enabled = action == 1;
    if (action == 1) { sys_trace_written = 0; sys_trace_at = (uint32_t)xTaskGetTickCount(); }
    uint32_t written = sys_trace_written;
    taskEXIT_CRITICAL();
    if (action != 2) { cc35_console_write("SYS TRACE OK\r\n"); return; }
    snprintf(sys_text, sizeof(sys_text), "TRACE BEGIN ticks_hz=125000 written=%lu retained=%lu\r\n",
        (unsigned long)written, (unsigned long)(written < SYS_TRACE_ITEMS ? written : SYS_TRACE_ITEMS));
    cc35_console_write(sys_text);
    for (uint32_t i = written > SYS_TRACE_ITEMS ? written - SYS_TRACE_ITEMS : 0; i < written; ++i) {
        const sys_trace_item_t *item = &sys_trace_ring[i % SYS_TRACE_ITEMS];
        snprintf(sys_text, sizeof(sys_text), "TRACE tick=%lu tag=%u phase=%c\r\n", (unsigned long)item->tick,
            item->tag, item->begin ? 'B' : 'E'); cc35_console_write(sys_text);
    }
    cc35_console_write("TRACE END\r\n");
}
#endif

static void sys_task(void *arg)
{
    unsigned request;
    uint8_t done = 1;
    (void)arg;
    sys_reset();
    const TickType_t fan_period = pdMS_TO_TICKS(100);
    for (;;) {
        TickType_t age = (TickType_t)(xTaskGetTickCount() - sys_fan_at);
        TickType_t wait = age < fan_period ? fan_period - age : 0;
        if (wait > pdMS_TO_TICKS(50)) { wait = pdMS_TO_TICKS(50); }
        if (xQueueReceive(sys_requests, &request, wait) == pdTRUE) {
            if (request == 0) { sys_reset(); }
            else if (request == 1) { sys_cpu(); }
            else if (request == 2) { sys_mem(); }
            else if (request == 3) { sys_stats_line(0); }
#if LV_TRACE
            else if (request >= 4 && request <= 6) { sys_trace_control(request - 4); }
#endif
            else {
                sys_period = (request & UINT16_MAX) - 7u;
                sys_log_at = (uint32_t)xTaskGetTickCount();
                cc35_console_write("SYS LOG OK\r\n");
#if CC35_SYS_TASKLOG
                sys_log_mode = request >> SYS_LOG_MODE_SHIFT;
                sys_task_count = sys_tasknames_age = sys_susp_max_us = 0;
                if (sys_log_mode != SYS_LOG_OFF) { sys_tasks_line(); }
#endif
            }
            xQueueSend(sys_replies, &done, portMAX_DELAY);
        }
        uint32_t now = (uint32_t)xTaskGetTickCount();
        /* The existing 50 ms wakeup also runs during blocking console playback.
         * A late wakeup produces one real sample, never synthetic catch-up samples. */
        age = (TickType_t)(now - sys_fan_at);
        if (age >= fan_period) {
            sys_fan_at = now - age % fan_period;
            fan_stats_sample();
        }
#if LV_TRACE
        if (sys_trace_enabled && (uint32_t)(now - sys_trace_at) >= pdMS_TO_TICKS(3000)) {
            taskENTER_CRITICAL(); sys_trace_enabled = 0; taskEXIT_CRITICAL();
        }
#endif
        if (sys_period && (uint32_t)(now - sys_log_at) >= pdMS_TO_TICKS(sys_period)) {
            sys_log_at = now;
#if CC35_SYS_TASKLOG
            /* Before the SYS t= line, so the PC has the matching per-task reading when the sample arrives.
             * Only the periodic stream: SYS STATS on demand stays exactly as it was. */
            if (sys_log_mode != SYS_LOG_OFF) { sys_tasks_line(); }
#endif
            sys_stats_line(1);
        }
        (void)prof_runtime_ticks();
    }
}

int sys_stats_start(void)
{
    sys_requests = xQueueCreateStatic(1, sizeof(unsigned), sys_request_storage, &sys_request_state);
    sys_replies = xQueueCreateStatic(1, 1, sys_reply_storage, &sys_reply_state);
    return !sys_requests || !sys_replies || !xTaskCreateStatic(sys_task, "sys_log",
        sizeof(sys_stack) / sizeof(StackType_t), NULL, CC35_PRIO_SYS_LOG, sys_stack, &sys_task_state) ? -1 : 0;
}

int sys_stats_command(const char *line)
{
    char word[4][16] = {{0}}; unsigned count = 0;
    while (isspace((unsigned char)*line)) { ++line; }
    if (toupper((unsigned char)line[0]) != 'S' || toupper((unsigned char)line[1]) != 'Y' ||
        toupper((unsigned char)line[2]) != 'S' || (line[3] && !isspace((unsigned char)line[3]))) { return 0; }
    int bad = 0;
    while (*line && count < 4) {
        unsigned n = 0;
        while (isspace((unsigned char)*line)) { ++line; }
        if (!*line) { break; }
        while (*line && !isspace((unsigned char)*line)) {
            if (n < 15) { word[count][n++] = (char)toupper((unsigned char)*line); }
            else { bad = 1; }
            ++line;
        }
        ++count;
    }
    while (isspace((unsigned char)*line)) { ++line; }
    bad |= *line != '\0';
    unsigned request = UINT32_MAX;
    if (!bad && count == 2) {
        const char *names[] = {"RESET", "CPU", "MEM", "STATS"};
        for (unsigned i = 0; i < 4; ++i) { if (!strcmp(word[1], names[i])) { request = i; } }
    }
    if (!bad && (count == 3 || count == 4) && !strcmp(word[1], "LOG")) {
        char *end; unsigned long period = strtoul(word[2], &end, 10);
        if (count == 3 && !strcmp(word[2], "OFF")) {
            request = 7u;
        } else if (!*end && isdigit((unsigned char)word[2][0]) && period >= 250 && period <= 60000) {
            unsigned mode = SYS_LOG_OFF;
            if (!strcmp(word[3], "TASKS")) { mode = SYS_LOG_TASKS; }
            else if (!strcmp(word[3], "TASKS=SCAN")) { mode = SYS_LOG_SCAN; }
            if (mode != SYS_LOG_OFF && !CC35_SYS_TASKLOG) {
                cc35_console_write("ERROR SYS per-task stream unavailable\r\n");
                return 1;
            }
            if (count == 3 || mode != SYS_LOG_OFF) {
                request = ((unsigned)period + 7u) | (mode << SYS_LOG_MODE_SHIFT);
            }
        }
    }
#if LV_TRACE
    if (!bad && count == 3 && !strcmp(word[1], "TRACE")) {
        if (!strcmp(word[2], "OFF")) { request = 4; }
        if (!strcmp(word[2], "ON")) { request = 5; }
        if (!strcmp(word[2], "DUMP")) { request = 6; }
    }
#endif
    if (request == UINT32_MAX || !sys_requests) {
        cc35_console_write("ERROR SYS RESET|CPU|MEM|STATS|LOG off|<250..60000> [tasks|tasks=scan]; TRACE on|off|dump requires LV_PROF=1 LV_TRACE=1\r\n");
    } else {
        uint8_t done;
        xQueueSend(sys_requests, &request, portMAX_DELAY); xQueueReceive(sys_replies, &done, portMAX_DELAY);
    }
    return 1;
}
