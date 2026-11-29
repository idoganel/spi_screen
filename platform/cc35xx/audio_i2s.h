#ifndef CC35_AUDIO_I2S_H
#define CC35_AUDIO_I2S_H
#include <stdint.h>
#ifndef CC35_ERASE_AUDIO
#define CC35_ERASE_AUDIO 0
#endif
#ifndef CC35_AUDIO_FRAMES
#define CC35_AUDIO_FRAMES 256U
#endif
#define AUDIO_I2S_FRAMES CC35_AUDIO_FRAMES
#if CC35_ERASE_AUDIO == 2
#include "audio_erase_core.h"
#define AUDIO_I2S_RING AUDIO_ERASE_BLOCKS(CC35_ERASE_AUDIO_MS)
#else
#define AUDIO_I2S_RING 4U
#endif
#define AUDIO_I2S_FAILED_RECOVERIES 3U
/* One priority-1 owner. Callback runs only in the priority-2 audio task and
 * must not block/yield or call the lifecycle API. This also makes timeout
 * cancellation a source-lifetime barrier on this single-core target.
 * Explicit positions let recovery regenerate unplayed queued samples. */
typedef void (*audio_i2s_source_t)(void *context, uint32_t position, int16_t *stereo, uint32_t frames);
typedef struct {
    uint32_t rate, position, underruns, min_fill, errors, recoveries, running;
    uint32_t fills, decode_max_cycles;
    uint32_t timeouts, drain_timeouts;
    uint32_t completed, failed_recoveries, failed;
    uint32_t out_current, out_next, clkcfg, dma_config, irq_flags, wclk;
    uint32_t sleep_owned, sleep_constraints, dependency;
    uint64_t decode_cycles;
} audio_i2s_stats_t;
int audio_i2s_start(uint32_t rate, uint32_t samples, audio_i2s_source_t source, void *context);
int audio_i2s_stop(void);
#if CC35_OTA_INSTALL && CC35_SIV_OTA
int audio_i2s_pause_for_flash(void);
void audio_i2s_resume_after_flash(void);
#endif
uint32_t audio_i2s_position(void);
/* Cheap atomic completion/failure snapshot; interpolation is never progress. */
void audio_i2s_progress(uint32_t *completed, uint32_t *failed);
void audio_i2s_stats(audio_i2s_stats_t *stats);
#if CC35_FLASH_RADIO_TEST
typedef struct {
    uint64_t silent_us;
    uint32_t underruns, recoveries, errors, min_ring;
    uint32_t session, streaming;
} audio_i2s_health_t;

/* Lifetime counters survive the ordinary per-play statistics reset. */
void audio_i2s_health(audio_i2s_health_t *health);
#endif
int audio_i2s_command(const char *line);
#endif
