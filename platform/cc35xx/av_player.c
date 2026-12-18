#include "av_player.h"
#include "play_stop.h"
#include "audio_i2s.h"
#include "asset_av.h"
#include "bringup.h"
#include "idle.h"
#include "sys_stats.h"
#include "sys_metrics.h"
#include "prof.h"
#include "st7789.h"
#include "video_profile.h"
#if CC35_LED
#include "led_strip.h"
#endif
#if CC35_WIFI
#include "asset_service.h"
#endif
#include <stdio.h>
#include <string.h>
#include <FreeRTOS.h>
#include <task.h>

/* One audio session covers every loop, so the clip wraps in the source callback instead of
 * stopping and restarting the I2S stream (stop + drain + prime cost ~10-30 ms of silence and a
 * late first video frame at every loop boundary). `total` is one clip, `limit` the whole play. */
typedef struct {
    asset_audio_t decoder; const asset_entry_t *entry; uint32_t position, total, limit;
#if CC35_WIFI && CC35_PLAY_STOP
    /* PS1 stop: 0 = play, 1 = ramp the next block to silence, 2 = silence. Written by the play
     * task, read by the audio task's refill callback. */
    volatile uint32_t fade;
#endif
} av_player_source_t;
#if CC35_WIFI && CC35_PLAY_STOP
#define AV_STOP_REASON " reason=stop"
#define AV_UPLOAD_REASON " reason=upload"
#define AV_REASON_FMT "%s"
#define AV_REASON_ARG reason,
#else
#define AV_REASON_FMT ""
#define AV_REASON_ARG
#endif
static uint32_t av_player_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
static int av_player_check(asset_av_watch_t *watch, uint32_t *completed)
{
    uint32_t failed;
    audio_i2s_progress(completed, &failed);
    return asset_av_watch_check(watch, av_player_ms(), *completed, failed != 0);
}
static void av_player_audio_fill(av_player_source_t *source, uint32_t position, int16_t *stereo, uint32_t frames)
{
    while (frames) {
        if (position >= source->limit) { memset(stereo, 0, frames * 4U); return; }
        /* A DMA block can straddle the loop point, so fill it in clip-sized pieces. */
        uint32_t clip = position % source->total, n = source->total - clip;
        if (n > frames) { n = frames; }
        if (clip != source->position) {
            /* Independent blocks bound recovery seek work to one video frame. */
            uint32_t f = 0;
            while (f + 1U < source->entry->frames && asset_audio_position(source->entry, f + 1U) <= clip) { ++f; }
            asset_audio_begin(&source->decoder, source->entry, f);
            source->position = asset_audio_position(source->entry, f);
            int16_t discard[64];
            while (source->position < clip) {
                uint32_t skip = clip - source->position;
                if (skip > 32) { skip = 32; }
                uint32_t read = asset_audio_read(&source->decoder, discard, skip);
                if (!read) { memset(stereo, 0, frames * 4U); return; }
                source->position += read;
            }
        }
        uint32_t read = asset_audio_read(&source->decoder, stereo, n);
        source->position += read;
        if (read < n) { memset(stereo + read * 2U, 0, (n - read) * 4U); }
        position += n; stereo += n * 2U; frames -= n;
    }
}
#if CC35_WIFI && CC35_PLAY_STOP
/* After a stop request the next block it fills is ramped to zero, and every later one is
 * zero. Blocks already queued play out first, so the stream ends on silence, not on a sample
 * mid-waveform (that step is the click an abrupt audio_i2s_stop leaves). */
static void av_player_audio(void *context, uint32_t position, int16_t *stereo, uint32_t frames)
{
    av_player_source_t *source = context;
    av_player_audio_fill(source, position, stereo, frames);
    uint32_t fade = source->fade;
    if (!fade) { return; }
    /* Fade 1: gain falls linearly to 0 over the block (frames is 256, a power of two).
     * Fade 2: gain 0. */
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t gain = fade == 1u ? (int32_t)(frames - 1u - i) : 0;
        stereo[i * 2u] = (int16_t)((stereo[i * 2u] * gain) / (int32_t)frames);
        stereo[i * 2u + 1u] = (int16_t)((stereo[i * 2u + 1u] * gain) / (int32_t)frames);
    }
    source->fade = 2u;
}
#else
static void av_player_audio(void *context, uint32_t position, int16_t *stereo, uint32_t frames)
{
    av_player_audio_fill(context, position, stereo, frames);
}
#endif
int av_player_play(const asset_entry_t *video, const asset_entry_t *track,
                   uint32_t loops, const asset_playback_io_t *io, char *text, size_t capacity)
{
    int error = 0, interrupted = 0;
#if CC35_WIFI && CC35_PLAY_STOP
    const char *reason = "";
#endif
    uint32_t start_tick = (uint32_t)xTaskGetTickCount(), idle = cc35_idle_ticks();
    uint64_t decode = 0, audio_decode = 0, wait = 0;
    uint32_t maximum = 0, audio_maximum = 0, underruns = 0, minimum = AUDIO_I2S_RING, errors = 0, recoveries = 0;
    asset_av_t av;
    asset_av_begin(&av, track->width, video->fps_num, video->fps_den);
    /* Entries are limited to 5 s and ASSET PLAY to 1000 loops, so the sample count fits 32 bits. */
    uint32_t total = asset_audio_position(track, track->frames), completed;
    uint32_t duration_ms = (uint32_t)(((uint64_t)total * 1000U + track->width - 1U) / track->width);
    asset_av_watch_t watch;
    /* Include start/drain acknowledgement time, and the per-clip margin of every loop. */
    asset_av_watch_begin(&watch, av_player_ms(), duration_ms * loops + (loops - 1U) * ASSET_AV_MARGIN_MS);
    av_player_source_t source;
    source.entry = track; source.position = 0; source.total = total; source.limit = total * loops;
#if CC35_WIFI && CC35_PLAY_STOP
    source.fade = 0;
#endif
    asset_audio_begin(&source.decoder, track, 0);
    sys_stats_play_begin();
    if (audio_i2s_start(track->width, source.limit, av_player_audio, &source)) { error = -1; }
    /* Frame timestamps for the gap metric. A frame that sends no pixels has no SPI completion, so
     * it is stamped as if it had taken as long as the last frame that did (see below). */
    uint32_t completion = 0, latency = 0;
    int previous_skip = 0;
    for (uint32_t loop = 0; loop < loops && !error && !interrupted; ++loop) {
        /* Audio runs on across loops; each loop's video clock starts at its own base sample. */
        uint32_t base = loop * total, next = 0;
#if CC35_VIDEO_PROFILE
        uint32_t sleep = 0;
#endif
        while (next < video->frames && !error) {
#if CC35_WIFI
#if CC35_PLAY_STOP
            if (asset_service_stop_requested()) { interrupted = 1; reason = AV_STOP_REASON; break; }
            if (asset_service_upload_pending()) { interrupted = 1; reason = AV_UPLOAD_REASON; break; }
#else
            if (asset_service_upload_pending()) { interrupted = 1; break; }
#endif
#endif
            uint32_t position = audio_i2s_position();
            error = av_player_check(&watch, &completed);
            if (error) { break; }
            uint32_t dropped_before = av.dropped;
            int32_t due = position < base ? -1 : asset_av_due(&av, next, video->frames, position - base);
            if (due < 0) {
#if CC35_VIDEO_PROFILE
                uint32_t sleep_start = prof_cycles();
#endif
                vTaskDelay(pdMS_TO_TICKS(1));
#if CC35_VIDEO_PROFILE
                sleep += prof_cycles() - sleep_start;
#endif
                continue;
            }
            uint32_t frame = (uint32_t)due, frame_decode = 0, buffer_index = 0, sent = 0;
            uint32_t frame_start_us = sys_stats_now_us();
            uint32_t work_start = prof_cycles(), late_before = av.late;
#if CC35_VIDEO_PROFILE
            uint32_t profile[ASSET_PROFILE_COUNT] = {0};
            profile[ASSET_PROFILE_SLEEP] = sleep;
            sleep = 0;
#endif
            for (uint32_t band = 0; band < 8; ++band) {
                asset_block_t block;
                uint32_t begin = prof_cycles();
                asset_error_t status = frame == next ? asset_entry_block(video, frame, band, &block) :
                    asset_av_band(video, frame, band, &block);
                if (status) { error = -1; break; }
#if CC35_VIDEO_PROFILE
                uint32_t lookup = prof_cycles() - begin;
#endif
#if CC35_VIDEO_PREFETCH
#if CC35_VIDEO_PROFILE
                uint32_t copy_start = prof_cycles();
#endif
                if (io->prepare) { io->prepare(frame == next ? video : NULL, frame, band, &block); }
#if CC35_VIDEO_PROFILE
                profile[ASSET_PROFILE_PREFETCH] += prof_cycles() - copy_start;
#endif
#endif
                if (block.codec == ASSET_SKIP) {
#if CC35_VIDEO_PROFILE
                    profile[ASSET_PROFILE_SKIP_RAW] += lookup;
#endif
                    continue;
                }
                /* Alternate bands: decode while the previous DMA is in flight. */
                uint8_t *buffer = io->buffers[buffer_index];
#if CC35_VIDEO_PROFILE
                uint32_t decode_start = prof_cycles();
#endif
                status = asset_block_decode(&block, buffer, ASSET_BAND_BYTES);
                uint32_t now = prof_cycles();
                frame_decode += now - begin;
#if CC35_VIDEO_PROFILE
                if (block.codec == ASSET_LZ4) { profile[ASSET_PROFILE_LZ4] += now - decode_start; }
                else { profile[ASSET_PROFILE_SKIP_RAW] += lookup + now - decode_start; }
#endif
                if (status) { error = -1; break; }
#if CC35_VIDEO_XFER == 1
                io->swap(buffer, block.raw_size);
#if CC35_VIDEO_PROFILE
                profile[ASSET_PROFILE_SWAP] += prof_cycles() - now;
#endif
#endif
                begin = prof_cycles();
                int wait_error = io->wait(io->context);
                now = prof_cycles();
                wait += now - begin;
#if CC35_VIDEO_PROFILE
                profile[ASSET_PROFILE_SPI_WAIT] += now - begin;
#endif
                if (wait_error || io->send(io->context, band, buffer, block.raw_size)) { error = -1; break; }
#if CC35_VIDEO_PROFILE
                profile[ASSET_PROFILE_HANDOFF] += prof_cycles() - now;
#endif
                buffer_index ^= 1U;
                ++sent;
            }
            uint32_t wait_start = prof_cycles();
            if (io->wait(io->context)) { error = -1; }
            uint32_t tail = prof_cycles() - wait_start;
            uint32_t now_us = sys_stats_now_us();
            wait += tail;
#if CC35_VIDEO_PREFETCH
            if (io->finish) { io->finish(); }
#endif
#if CC35_VIDEO_PROFILE
            profile[ASSET_PROFILE_SPI_WAIT] += tail;
            if (!error) { video_profile_record(profile); }
#endif
            decode += frame_decode;
            if (frame_decode > maximum) { maximum = frame_decode; }
            if (!error) {
#if CC35_LED
                /* The shared send callback replaces these colours on band 0.
                 * Refresh even if no bands were sent for this frame. */
                led_strip_ambient((const uint32_t *)io->context);
#endif
                asset_av_present(&av, frame, audio_i2s_position() - base);
                /* Pixel frames complete after decode and SPI (~25 ms for a full frame), but a frame
                 * with only SKIP bands completes at once, which made the gap before it
                 * ~33 ms + latency and the gap after it ~33 ms - latency: a false >50 ms gap once
                 * per held frame. Stamp it where a frame with the previous latency would have
                 * completed. Gaps across the loop wrap are recorded like any other. */
                uint32_t stamp = sys_video_frame_stamp(frame_start_us, now_us, sent != 0, &latency);
                /* A SKIP that is already late can be followed immediately by the next frame. */
                if (!sent && av.late != late_before && stamp - now_us <= latency) { stamp = now_us; }
                /* A prediction can still overlap a quick catch-up frame. Keep its successor
                 * at the same stamp rather than turning that overlap into an RTC wrap. */
                if (previous_skip && completion - stamp <= SYS_FRAME_HELD_US) { stamp = completion; }
                /* Work, decode and SPI-wait cycles can under-read if erase masks IRQs inside a frame. */
                sys_stats_video(prof_cycles_to_us(prof_cycles() - work_start), prof_cycles_to_us(frame_decode),
                    av.late - late_before, av.dropped - dropped_before,
                    stamp, av.presented > 1 ? stamp - completion : 0u);
                completion = stamp;
                previous_skip = !sent;
            }
            next = frame + 1U;
        }
    }
    /* Do not cut off the last frame's audio when video decode finishes early. */
    while (!error && !interrupted) {
#if CC35_WIFI
#if CC35_PLAY_STOP
        if (asset_service_stop_requested()) { interrupted = 1; reason = AV_STOP_REASON; break; }
        if (asset_service_upload_pending()) { interrupted = 1; reason = AV_UPLOAD_REASON; break; }
#else
        if (asset_service_upload_pending()) { interrupted = 1; break; }
#endif
#endif
        error = av_player_check(&watch, &completed);
        if (error || completed >= source.limit) { break; }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
#if CC35_WIFI && CC35_PLAY_STOP
    if (interrupted && asset_service_stop_requested()) {
        /* Let the ring play out and the ramp block after it (RING + 2 blocks), then stop. */
        source.fade = 1u;
        vTaskDelay(pdMS_TO_TICKS(((AUDIO_I2S_RING + 2U) * AUDIO_I2S_FRAMES * 1000U) / track->width + 1U));
    }
#endif
    if (audio_i2s_stop()) { error = -3; }
    audio_i2s_stats_t s; audio_i2s_stats(&s);
    if (s.failed && !error) { error = -5; }
    audio_decode += s.decode_cycles;
    if (s.decode_max_cycles > audio_maximum) { audio_maximum = s.decode_max_cycles; }
    underruns += s.underruns; errors += s.errors; recoveries += s.recoveries;
    if (s.min_fill < minimum) { minimum = s.min_fill; }
    if (error) {
        snprintf(text, capacity, "AUDIO ERROR play error=%d completed=%lu failed_recoveries=%lu failed=%lu; device RESET required if failed=1\r\n",
            error, (unsigned long)s.completed, (unsigned long)s.failed_recoveries, (unsigned long)s.failed);
        cc35_console_write(text);
    }
    sys_stats_play_end();
    uint32_t ticks = (uint32_t)xTaskGetTickCount() - start_tick;
    uint32_t idle_pct = ticks ? (cc35_idle_ticks() - idle) * 100U / ticks : 0;
    st7789_window_stats_t windows = st7789_window_stats();
    snprintf(text, capacity, "ASSET AV %s frames=%lu late=%lu dropped=%lu underruns=%lu min_ring=%lu offset_ms_min/avg/max=%ld/%ld/%ld video_decode_us_avg/max=%llu/%llu audio_decode_us_per_video_frame=%llu audio_refill_us_max=%llu i2s_errors=%lu recoveries=%lu idle_pct=%lu interrupted=%u" AV_REASON_FMT " error=%d windows_cmd=%lu windows_continued=%lu spi_wait_us/frame=%llu",
        video->name, (unsigned long)av.presented, (unsigned long)av.late, (unsigned long)av.dropped,
        (unsigned long)underruns, (unsigned long)minimum, (long)(av.offset_min_us / 1000),
        (long)(av.presented ? av.offset_sum_us / av.presented / 1000 : 0), (long)(av.offset_max_us / 1000),
        (unsigned long long)(av.presented ? decode * 1000000U / prof_hz() / av.presented : 0),
        (unsigned long long)((uint64_t)maximum * 1000000U / prof_hz()),
        (unsigned long long)(av.presented ? audio_decode * 1000000U / prof_hz() / av.presented : 0),
        (unsigned long long)((uint64_t)audio_maximum * 1000000U / prof_hz()),
        (unsigned long)errors, (unsigned long)recoveries, (unsigned long)idle_pct, interrupted != 0, AV_REASON_ARG error,
        (unsigned long)windows.windows_cmd, (unsigned long)windows.windows_continued,
        (unsigned long long)(av.presented ? wait * 1000000U / prof_hz() / av.presented : 0));
    size_t used = strlen(text);
    sys_stats_play_format(text + used, capacity - used);
    cc35_console_write(text);
    return error;
}
