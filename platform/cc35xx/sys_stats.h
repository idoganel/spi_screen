#ifndef CC35_SYS_STATS_H
#define CC35_SYS_STATS_H
#include <stddef.h>
#include <stdint.h>
int sys_stats_start(void);
int sys_stats_command(const char *line);
#if CC35_FLASH_RADIO_TEST
typedef struct { uint32_t frames, spi_errors, gap_us, missed; } sys_stats_health_t;
void sys_stats_health(sys_stats_health_t *out);
#endif
/* All producers are bounded and allocation/output free. */
#if CC35_OTA_LITE
#define sys_stats_spi_begin(bytes) ((void)(bytes))
#define sys_stats_spi_end(success) ((void)(success))
#define sys_stats_spi_error() ((void)0)
#define sys_stats_http(bytes) ((void)(bytes))
#define sys_stats_audio(underruns, fill) ((void)0)
#else
void sys_stats_refresh(uint32_t us, uint32_t now_us);
void sys_stats_refresh_pause(void);
uint32_t sys_stats_now_us(void);
void sys_stats_video(uint32_t frame_us, uint32_t decode_us, uint32_t late, uint32_t dropped,
                     uint32_t stamp_us, uint32_t period_us);
#if CC35_OTA_INSTALL
void sys_stats_erase_begin(void);
void sys_stats_erase_end(void);
#endif
void sys_stats_pool(uint32_t total, uint32_t free_bytes, uint32_t high, uint32_t frag);
void sys_stats_spi_begin(uint32_t bytes);
void sys_stats_spi_end(int success);
void sys_stats_spi_error(void);
void sys_stats_http(uint32_t bytes);
void sys_stats_audio(uint32_t underruns, uint32_t fill);
void sys_stats_play_begin(void);
void sys_stats_play_end(void);
void sys_stats_play_format(char *out, size_t capacity);
int sys_timeline_command(const char *line);
#endif
#if CC35_BENCH_TRACE && !CC35_OTA_LITE
void sys_timeline_event(unsigned type, uint32_t value);
#else
#define sys_timeline_event(type, value) ((void)0)
#endif
enum {
    SYS_TIMELINE_FRAME, SYS_TIMELINE_LATE_FRAME, SYS_TIMELINE_VERIFY_START,
    SYS_TIMELINE_VERIFY_END, SYS_TIMELINE_HTTP, SYS_TIMELINE_AUDIO, SYS_TIMELINE_LCD,
    SYS_TIMELINE_ERASE_START, SYS_TIMELINE_ERASE_END
};
/* Captures the exact allocated stack span from the kernel creation hook. */
void sys_stats_task_create(void *task, uint32_t bytes);
void sys_stats_task_delete(void *task);
#ifndef LV_TRACE
#define LV_TRACE 0
#endif
#if LV_TRACE
void sys_trace(unsigned tag, unsigned begin);
#else
#define sys_trace(tag, begin) ((void)0)
#endif
enum { SYS_TRACE_REFRESH, SYS_TRACE_RENDER, SYS_TRACE_FLUSH, SYS_TRACE_WAIT, SYS_TRACE_DMA };
#endif
