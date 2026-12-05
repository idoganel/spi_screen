/* The real A/V player with fake I2S/SPI and separate RTC and cycle clocks. */
#include "asset_encode.h"
#include "sys_metrics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <FreeRTOS.h>
#include <task.h>
#include "audio_i2s.h"
#include "bringup.h"
#include "idle.h"
#include "prof.h"
#include "st7789.h"
#include "sys_stats.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define FRAMES 12U
#define RATE 44100U
#define PER_FRAME (RATE / 30U)
/* A full frame is eight bands: 8 * (0.3 + 2.8) ms, about the 25 ms measured on the board. */
#define DECODE_US 300U
#define XFER_US 2800U
#define ERASE_US 17000000U

static uint64_t t_us;
static uint64_t dma_end;
static uint32_t erase_us, rtc_offset;
static unsigned waits, stall_at, sends, stop_at, erase_after_frame, erase_at_wait;
static void fake_pump(void);
static void fake_erase(void) { t_us += ERASE_US; erase_us += ERASE_US; }

/* --- RTOS, profiler and console fakes --- */
uint32_t xTaskGetTickCount(void) { return (uint32_t)((t_us - erase_us) / 1000U); }
void vTaskDelay(TickType_t ticks) { t_us = (t_us / 1000U + ticks) * 1000U; CHECK(t_us < 120000000U); fake_pump(); }
/* PS1: the stop request (a flag the HTTP task sets) and the upload flag. */
volatile int asset_service_stop_flag, asset_service_play_flag;
int asset_service_upload_pending(void) { return 0; }
uint32_t prof_cycles(void) { return (uint32_t)((t_us - erase_us) * 160U); }
uint32_t prof_cycles_to_us(uint32_t delta) { return delta / 160U; }
uint32_t prof_hz(void) { return 160000000U; }
uint32_t cc35_idle_ticks(void) { return 0; }
void cc35_console_write(const char *text) { (void)text; }
st7789_window_stats_t st7789_window_stats(void) { st7789_window_stats_t s = {0, 0}; return s; }

/* --- statistics, exactly the target's recording rule (sys_stats.c: sys_stats_video) --- */
static sys_gaps_t gaps;
static uint32_t period_log[4 * FRAMES * 8U], periods_logged, video_calls;
static uint32_t last_stamp;
static int playing;
uint32_t sys_stats_now_us(void) { return (uint32_t)t_us + rtc_offset; }
void sys_stats_video(uint32_t frame_us, uint32_t decode_us, uint32_t late, uint32_t dropped,
                     uint32_t stamp_us, uint32_t period_us)
{
    (void)frame_us; (void)decode_us; (void)late; (void)dropped;
    CHECK(playing);
    CHECK(period_us == (video_calls ? stamp_us - last_stamp : 0u));
    last_stamp = stamp_us;
    ++video_calls;
    if (period_us) {
        CHECK(periods_logged < sizeof(period_log) / sizeof(period_log[0]));
        period_log[periods_logged++] = period_us;
        sys_gaps_add(&gaps, period_us);
    }
    if (video_calls == erase_after_frame) { fake_erase(); }
}
void sys_stats_play_begin(void)
{
    CHECK(!playing);
    playing = 1;
    gaps = (sys_gaps_t){0};
    periods_logged = video_calls = 0;
}
void sys_stats_play_end(void) { CHECK(playing); playing = 0; }
void sys_stats_play_format(char *out, size_t capacity) { CHECK(capacity); out[0] = 0; }

/* --- I2S stream: positions follow the clock; blocks are requested like the DMA service does --- */
#define BLOCK AUDIO_I2S_FRAMES
static struct {
    int running;
    uint32_t limit, filled, stopped_at;
    uint64_t start_us;
    audio_i2s_source_t source;
    void *context;
    unsigned starts, stops;
} fake;
static int16_t *captured;
static uint32_t captured_frames;
static uint32_t fake_elapsed(void)
{
    return fake.running ? (uint32_t)((t_us - erase_us - fake.start_us) * RATE / 1000000U) : fake.stopped_at;
}
static uint32_t fake_padded(void) { return (fake.limit + BLOCK - 1U) / BLOCK * BLOCK; }
static uint32_t fake_completed(void)
{
    uint32_t done = fake_elapsed() / BLOCK * BLOCK;
    return done > fake_padded() ? fake_padded() : done;
}
static void fake_pump(void)
{
    if (!fake.running) { return; }
    int16_t block[BLOCK * 2U];
    while (fake.filled < fake_completed() + AUDIO_I2S_RING * BLOCK &&
           fake.filled < fake_padded() + AUDIO_I2S_RING * BLOCK) {
        fake.source(fake.context, fake.filled, block, BLOCK);
        CHECK(fake.filled + BLOCK <= captured_frames);
        memcpy(captured + fake.filled * 2U, block, sizeof(block));
        fake.filled += BLOCK;
    }
}
int audio_i2s_start(uint32_t rate, uint32_t samples, audio_i2s_source_t source, void *context)
{
    CHECK(rate == RATE && samples && source);
    ++fake.starts;
    fake.running = 1; fake.limit = samples; fake.filled = 0; fake.start_us = t_us - erase_us;
    fake.source = source; fake.context = context;
    fake_pump(); /* Prime the ring. */
    return 0;
}
int audio_i2s_stop(void)
{
    fake.stopped_at = fake_elapsed(); fake.running = 0; ++fake.stops;
    return 0;
}
uint32_t audio_i2s_position(void)
{
    fake_pump();
    uint32_t position = fake_elapsed();
    return position > fake.limit ? fake.limit : position;
}
void audio_i2s_progress(uint32_t *completed, uint32_t *failed)
{
    fake_pump();
    *completed = fake_completed(); *failed = 0;
}
void audio_i2s_stats(audio_i2s_stats_t *stats)
{
    memset(stats, 0, sizeof(*stats));
    stats->min_fill = AUDIO_I2S_RING; stats->completed = fake_completed();
}

#include "../platform/cc35xx/av_player.c"

/* --- SPI fake: decode cost is charged at hand-off, the transfer runs behind it --- */
static int io_wait(void *context)
{
    (void)context;
    ++waits;
    if (waits == stall_at) { t_us += 60000U; } /* One SPI stall: a genuinely late frame. */
    if (t_us < dma_end) { t_us = dma_end; }
    if (waits == erase_at_wait) { fake_erase(); }
    return 0;
}
static int io_send(void *context, unsigned band, const void *pixels, uint32_t bytes)
{
    (void)context; (void)band; (void)pixels; (void)bytes;
    if (++sends >= stop_at && stop_at) { asset_service_stop_flag = 1; }
    t_us += DECODE_US;
    dma_end = t_us + XFER_US;
    return 0;
}

static int16_t clip_left(uint32_t clip) { return (int16_t)((clip * 37U) & 0x7fffU); }

/* Frame colours: equal neighbours encode as eight SKIP bands, a changed colour as eight pixel
 * bands. Skips follow full frames, as in the owner's clip. */
static const uint8_t colours[FRAMES] = {10, 10, 50, 50, 90, 130, 130, 170, 210, 210, 30, 70};
#define SKIPS 4U

static asset_blob_t build_pack(void)
{
    asset_encoder_t encoder;
    asset_blob_t video = {0}, result = {0};
    uint8_t *rgb = malloc(240U * 240U * 3U);
    CHECK(rgb);
    CHECK(asset_encode_begin(&encoder, "clip", ASSET_VIDEO, 240, 240, 30, 0, 0, 0, 1));
    for (unsigned f = 0; f < FRAMES; ++f) {
        memset(rgb, colours[f], 240U * 240U * 3U);
        CHECK(asset_encode_frame(&encoder, rgb));
    }
    CHECK(asset_encode_finish(&encoder, NULL, &video));
    asset_encode_destroy(&encoder); free(rgb);
    asset_pack_t pack;
    CHECK(asset_pack_open(&pack, video.data, video.size) == ASSET_OK);
    CHECK(asset_encode_begin(&encoder, "clip_audio", ASSET_AUDIO, RATE, 2, 30, 0, 0, 0, 1));
    encoder.entry.format = ASSET_PCM16;
    int16_t *pcm = malloc(PER_FRAME * 2U * sizeof(*pcm));
    CHECK(pcm);
    for (uint32_t f = 0; f < FRAMES; ++f) {
        for (uint32_t s = 0; s < PER_FRAME; ++s) {
            int16_t left = clip_left(f * PER_FRAME + s);
            pcm[s * 2U] = left; pcm[s * 2U + 1U] = (int16_t)~left;
        }
        CHECK(asset_encode_audio(&encoder, pcm, PER_FRAME));
    }
    CHECK(asset_encode_finish(&encoder, &pack, &result));
    asset_encode_destroy(&encoder); free(pcm); free(video.data);
    return result;
}

static void reset_run(uint32_t loops, unsigned stall)
{
    memset(&fake, 0, sizeof(fake));
    memset(&gaps, 0, sizeof(gaps));
    free(captured);
    captured_frames = (FRAMES * PER_FRAME * loops + BLOCK - 1U) / BLOCK * BLOCK + 8U * BLOCK;
    captured = calloc((size_t)captured_frames * 2U, sizeof(*captured));
    CHECK(captured);
    t_us = 1234567U; dma_end = 0; waits = 0; sends = 0; stall_at = stall;
    erase_us = rtc_offset = erase_after_frame = erase_at_wait = 0;
}

int main(void)
{
    asset_blob_t blob = build_pack();
    asset_pack_t pack;
    asset_entry_t video, audio;
    CHECK(asset_pack_open(&pack, blob.data, blob.size) == ASSET_OK);
    CHECK(!asset_pack_find(&pack, "clip", &video) && !asset_audio_find(&pack, &video, &audio));
    CHECK(video.frames == FRAMES && audio.width == RATE);
    static uint8_t bands[2][ASSET_BAND_BYTES];
    asset_playback_io_t io = {{bands[0], bands[1]}, NULL, io_wait, io_send, NULL};
    char text[2048];
    const uint32_t loops = 6;

    /* 1. Six loops, nothing late: every frame is presented on its slot. */
    reset_run(loops, 0);
    CHECK(!av_player_play(&video, &audio, loops, &io, text, sizeof(text)));
    printf("6 loops: periods=%u over33=%u over50=%u over66=%u gap_us min=%u max=%u sd=%u audio_starts=%u\n",
        gaps.periods.count, gaps.periods.over33, gaps.periods.over50, gaps.over66, gaps.min, gaps.max,
        sys_gaps_sd(&gaps), fake.starts);
    CHECK(strstr(text, " frames=72 late=0 dropped=0 underruns=0 "));
    CHECK(video_calls == FRAMES * loops);
    /* Eight SKIP bands send nothing: only pixel frames reach the SPI. */
    CHECK(sends == (FRAMES - SKIPS) * 8U * loops);
    /* One gap per frame after the first, including the 5 across loop wraps (board: 894 of 899). */
    CHECK(gaps.periods.count == FRAMES * loops - 1U);
    /* Board: 6 false gaps over 50 ms (58.3 ms) and 6 of 8 ms, one pair per loop. */
    CHECK(gaps.periods.over50 == 0 && gaps.over66 == 0);
    CHECK(gaps.min >= 32000U && gaps.max <= 35000U);
    CHECK(sys_gaps_sd(&gaps) < 1500U);
    /* The audio stream is started once and wraps inside the source. */
    CHECK(fake.starts == 1 && fake.stops == 1);
    uint32_t total = FRAMES * PER_FRAME, limit = total * loops;
    for (uint32_t p = 0; p < limit; ++p) {
        int16_t left = clip_left(p % total);
        if (captured[p * 2U] != left || captured[p * 2U + 1U] != (int16_t)~left) {
            fprintf(stderr, "audio mismatch at %u (loop %u offset %u)\n", p, p / total, p % total);
            return 1;
        }
    }
    for (uint32_t p = limit; p < limit + 2U * BLOCK; ++p) { CHECK(!captured[p * 2U] && !captured[p * 2U + 1U]); }
    /* The last audio block was padded, not the last frame cut off. */
    CHECK(fake_completed() >= limit);

    /* 2. A genuinely late frame must still count. */
    reset_run(3, 30);
    CHECK(!av_player_play(&video, &audio, 3, &io, text, sizeof(text)));
    CHECK(gaps.max >= 60000U && gaps.max < 100000U);
    CHECK(gaps.periods.over50 >= 1 && gaps.periods.over50 <= 3);
    CHECK(fake.starts == 1);

    /* Pause after frame 2 (SKIP-only). The RTC crosses wrap during the erase. */
    reset_run(1, 0);
    erase_after_frame = 2;
    rtc_offset = UINT32_MAX - (uint32_t)t_us - 100000U;
    CHECK(!av_player_play(&video, &audio, 1, &io, text, sizeof(text)));
    CHECK(gaps.periods.over50 == 1 && gaps.periods.count == FRAMES - 1);
    CHECK(gaps.max == period_log[1] && gaps.held_us == gaps.max);
    CHECK(period_log[0] >= 32000U && period_log[0] <= 35000U);
    CHECK(period_log[1] >= ERASE_US + 32000U && period_log[1] <= ERASE_US + 35000U);
    CHECK(period_log[2] >= 32000U && period_log[2] <= 35000U);
    CHECK(gaps.sum_sq != UINT64_MAX);
    printf("RTC wrap and 17 s erase: preceding=%u erase_gap=%u following=%u us\n",
        period_log[0], period_log[1], period_log[2]);

    /* Erase in frame 3's last SPI wait must not be projected onto the following SKIP. */
    reset_run(1, 0);
    erase_at_wait = 19;
    CHECK(!av_player_play(&video, &audio, 1, &io, text, sizeof(text)));
    CHECK(gaps.periods.over50 == 1 && gaps.max >= ERASE_US + 32000U);
    CHECK(period_log[2] >= 32000U && period_log[2] <= 35000U);

    /* 3. One loop and a second play restart the audio cleanly. */
    reset_run(1, 0);
    CHECK(!av_player_play(&video, &audio, 1, &io, text, sizeof(text)));
    CHECK(gaps.periods.count == FRAMES - 1U && gaps.periods.over50 == 0);
    for (uint32_t p = 0; p < total; ++p) { CHECK(captured[p * 2U] == clip_left(p)); }
    CHECK(!av_player_play(&video, &audio, 1, &io, text, sizeof(text)));
    CHECK(fake.starts == 2);

    /* 4. A stop request ends the play at a frame boundary and the audio ends on silence, not a
     * sample mid-waveform (an abrupt stop clicks). */
    reset_run(6, 0);
    stop_at = 100; asset_service_stop_flag = 0;
    CHECK(!av_player_play(&video, &audio, 6, &io, text, sizeof(text)));
    stop_at = 0; asset_service_stop_flag = 0;
    CHECK(strstr(text, " interrupted=1 reason=stop error=0 "));
    CHECK(!strstr(text, " frames=72 "));
    CHECK(sends >= 100u && sends < 100u + 8u); /* at most the frame in flight finished */
    CHECK(fake.stops == 1 && fake.starts == 1);
    {
        uint32_t last = 0;
        for (uint32_t p = 0; p < captured_frames; ++p) { if (captured[p * 2U] || captured[p * 2U + 1U]) { last = p; } }
        CHECK(last > 2U * BLOCK && last < captured_frames - BLOCK);
        int32_t tail = captured[last * 2U] < 0 ? -captured[last * 2U] : captured[last * 2U];
        CHECK(tail <= 600); /* ramped to silence; an abrupt cut would end at full-scale audio */
    }
    /* A new play starts normally: the stop request belongs to the earlier play. */
    reset_run(1, 0);
    CHECK(!av_player_play(&video, &audio, 1, &io, text, sizeof(text)));
    CHECK(strstr(text, " interrupted=0 error=0 "));

    free(captured); free(blob.data);
    puts("av_player PASS: loop wrap keeps audio running and records every gap, held frames add no false gap, a late frame still counts");
    return 0;
}
