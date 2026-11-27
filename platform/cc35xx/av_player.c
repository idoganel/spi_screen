#include "av_player.h"
#include "audio_i2s.h"
#include "asset_av.h"
#include "bringup.h"
#include "idle.h"
#include "sys_stats.h"
#include "prof.h"
#include "st7789.h"
#if CC35_WIFI
#include "asset_service.h"
#endif
#include <stdio.h>
#include <string.h>
#include <FreeRTOS.h>
#include <task.h>

typedef struct { asset_audio_t decoder; const asset_entry_t *entry; uint32_t position; } av_player_source_t;
/* A/V playback has one console owner; keep its report off the 4 KiB stack. */
static char av_player_text[640] __attribute__((section(".internalRAM.bss.assets")));
static uint32_t av_player_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
static int av_player_check(asset_av_watch_t *watch, uint32_t *completed)
{
    uint32_t failed;
    audio_i2s_progress(completed, &failed);
    return asset_av_watch_check(watch, av_player_ms(), *completed, failed != 0);
}
static void av_player_audio(void *context, uint32_t position, int16_t *stereo, uint32_t frames)
{
    av_player_source_t *source = context;
    uint32_t total = asset_audio_position(source->entry, source->entry->frames);
    if (position >= total) { memset(stereo, 0, frames * 4U); return; }
    if (position != source->position) {
        /* Independent blocks bound recovery seek work to one video frame. */
        uint32_t f = 0;
        while (f + 1U < source->entry->frames && asset_audio_position(source->entry, f + 1U) <= position) { ++f; }
        asset_audio_begin(&source->decoder, source->entry, f);
        source->position = asset_audio_position(source->entry, f);
        int16_t discard[64];
        while (source->position < position) {
            uint32_t n = position - source->position;
            if (n > 32) { n = 32; }
            uint32_t read = asset_audio_read(&source->decoder, discard, n);
            if (!read) { memset(stereo, 0, frames * 4U); return; }
            source->position += read;
        }
    }
    uint32_t n = asset_audio_read(&source->decoder, stereo, frames);
    source->position += n;
    if (n < frames) { memset(stereo + n * 2U, 0, (frames - n) * 4U); }
}
int av_player_play(const asset_entry_t *video, const asset_entry_t *track,
                   uint32_t loops, const asset_playback_io_t *io)
{
    int error = 0, interrupted = 0;
    uint32_t start_tick = (uint32_t)xTaskGetTickCount(), idle = cc35_idle_ticks();
    uint64_t decode = 0, audio_decode = 0, wait = 0;
    uint32_t maximum = 0, audio_maximum = 0, underruns = 0, minimum = AUDIO_I2S_RING, errors = 0, recoveries = 0;
    asset_av_t av;
    asset_av_begin(&av, track->width, video->fps_num, video->fps_den);
    for (uint32_t loop = 0; loop < loops && !error && !interrupted; ++loop) {
        uint32_t total = asset_audio_position(track, track->frames), completed;
        uint32_t duration_ms = (uint32_t)(((uint64_t)total * 1000U + track->width - 1U) / track->width);
        asset_av_watch_t watch;
        /* Include start/drain acknowledgement time in the per-clip deadline. */
        asset_av_watch_begin(&watch, av_player_ms(), duration_ms);
        av_player_source_t source;
        source.entry = track; source.position = 0;
        asset_audio_begin(&source.decoder, track, 0);
        if (audio_i2s_start(track->width, total, av_player_audio, &source)) { error = -1; }
        uint32_t next = 0, completion = 0;
        while (next < video->frames && !error) {
#if CC35_WIFI
            if (asset_service_upload_pending()) { interrupted = 1; break; }
#endif
            uint32_t position = audio_i2s_position();
            error = av_player_check(&watch, &completed);
            if (error) { break; }
            uint32_t dropped_before = av.dropped;
            int32_t due = asset_av_due(&av, next, video->frames, position);
            if (due < 0) { vTaskDelay(pdMS_TO_TICKS(1)); continue; }
            uint32_t frame = (uint32_t)due, frame_decode = 0, buffer_index = 0;
            uint32_t frame_start = prof_cycles(), late_before = av.late;
            for (uint32_t band = 0; band < 8; ++band) {
                asset_block_t block;
                uint32_t begin = prof_cycles();
                asset_error_t status = frame == next ? asset_entry_block(video, frame, band, &block) :
                    asset_av_band(video, frame, band, &block);
                if (status) { error = -1; break; }
                if (block.codec == ASSET_SKIP) { continue; }
                /* Alternate bands: decode while the previous DMA is in flight. */
                uint8_t *buffer = io->buffers[buffer_index];
                status = asset_block_decode(&block, buffer, ASSET_BAND_BYTES);
                frame_decode += prof_cycles() - begin;
                if (status) { error = -1; break; }
                begin = prof_cycles();
                int wait_error = io->wait(io->context);
                wait += prof_cycles() - begin;
                if (wait_error || io->send(io->context, band, buffer, block.raw_size)) { error = -1; break; }
                buffer_index ^= 1U;
            }
            uint32_t wait_start = prof_cycles();
            if (io->wait(io->context)) { error = -1; }
            wait += prof_cycles() - wait_start;
            decode += frame_decode;
            if (frame_decode > maximum) { maximum = frame_decode; }
            if (!error) { asset_av_present(&av, frame, audio_i2s_position()); }
            if (!error) {
                uint32_t now = prof_cycles();
                sys_stats_video(prof_cycles_to_us(now - frame_start), prof_cycles_to_us(frame_decode),
                    av.late - late_before, av.dropped - dropped_before,
                    next ? prof_cycles_to_us(now - completion) : 0u);
                completion = now;
            }
            next = frame + 1U;
        }
        /* Do not cut off the last frame's audio when video decode finishes early. */
        while (!error && !interrupted) {
#if CC35_WIFI
            if (asset_service_upload_pending()) { interrupted = 1; break; }
#endif
            error = av_player_check(&watch, &completed);
            if (error || completed >= total) { break; }
            vTaskDelay(pdMS_TO_TICKS(1));
        }
        if (audio_i2s_stop()) { error = -3; }
        audio_i2s_stats_t s; audio_i2s_stats(&s);
        if (s.failed && !error) { error = -5; }
        audio_decode += s.decode_cycles;
        if (s.decode_max_cycles > audio_maximum) { audio_maximum = s.decode_max_cycles; }
        underruns += s.underruns; errors += s.errors; recoveries += s.recoveries;
        if (s.min_fill < minimum) { minimum = s.min_fill; }
        if (error) {
            snprintf(av_player_text, sizeof(av_player_text), "AUDIO ERROR play error=%d completed=%lu failed_recoveries=%lu failed=%lu; device RESET required if failed=1\r\n",
                error, (unsigned long)s.completed, (unsigned long)s.failed_recoveries, (unsigned long)s.failed);
            cc35_console_write(av_player_text);
        }
    }
    uint32_t ticks = (uint32_t)xTaskGetTickCount() - start_tick;
    uint32_t idle_pct = ticks ? (cc35_idle_ticks() - idle) * 100U / ticks : 0;
    st7789_window_stats_t windows = st7789_window_stats();
    snprintf(av_player_text, sizeof(av_player_text), "ASSET AV %s frames=%lu late=%lu dropped=%lu underruns=%lu min_ring=%lu offset_ms_min/avg/max=%ld/%ld/%ld video_decode_us_avg/max=%llu/%llu audio_decode_us_per_video_frame=%llu audio_refill_us_max=%llu i2s_errors=%lu recoveries=%lu idle_pct=%lu interrupted=%u error=%d windows_cmd=%lu windows_continued=%lu spi_wait_us/frame=%llu\r\n",
        video->name, (unsigned long)av.presented, (unsigned long)av.late, (unsigned long)av.dropped,
        (unsigned long)underruns, (unsigned long)minimum, (long)(av.offset_min_us / 1000),
        (long)(av.presented ? av.offset_sum_us / av.presented / 1000 : 0), (long)(av.offset_max_us / 1000),
        (unsigned long long)(av.presented ? decode * 1000000U / prof_hz() / av.presented : 0),
        (unsigned long long)((uint64_t)maximum * 1000000U / prof_hz()),
        (unsigned long long)(av.presented ? audio_decode * 1000000U / prof_hz() / av.presented : 0),
        (unsigned long long)((uint64_t)audio_maximum * 1000000U / prof_hz()),
        (unsigned long)errors, (unsigned long)recoveries, (unsigned long)idle_pct, interrupted != 0, error,
        (unsigned long)windows.windows_cmd, (unsigned long)windows.windows_continued,
        (unsigned long long)(av.presented ? wait * 1000000U / prof_hz() / av.presented : 0));
    cc35_console_write(av_player_text);
    return error;
}
