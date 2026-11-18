/* I2SWFF3 pin/clock/queue ownership and bounded drain adapted from doom_cc35.
 * No mixer: sources generate one packed PCM16 stereo transaction at a time. */
#include "audio_i2s.h"
#include "bringup.h"
#include "prof.h"
#include "ti_drivers_config.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <FreeRTOS.h>
#include <task.h>
#include <semphr.h>
#include <ti/drivers/I2S.h>
#include <ti/drivers/utils/List.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(driverlib/i2s.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)

#define AUDIO_RAM __attribute__((section(".internalRAM.bss.audio"), aligned(8)))
#define AUDIO_ACK_MS 250U
#define AUDIO_DRAIN_MS 50U
static int16_t audio_i2s_pcm[AUDIO_I2S_RING][AUDIO_I2S_FRAMES * 2U] AUDIO_RAM;
/* Only the console owner formats diagnostics, never the refill task/ISR. */
static char audio_i2s_text[384] AUDIO_RAM;
_Static_assert(sizeof(audio_i2s_pcm) == 4096, "audited four-transaction DMEM ring");
static struct {
    I2S_Transaction tx[AUDIO_I2S_RING];
    List_List writes, free;
    StaticTask_t tcb;
    StackType_t stack[768];
    StaticSemaphore_t ack_storage;
    SemaphoreHandle_t ack;
    TaskHandle_t task;
    I2S_Handle handle;
    audio_i2s_source_t source;
    void *context;
    audio_i2s_stats_t stats;
    volatile uint32_t request, fault, wanted;
    uint32_t queued, total, completed, progress_ms;
    uint32_t backoff, retry_ms, healthy_ms, recovering, drain_ms, draining;
    uint32_t tone_hz;
    uint32_t handle_rate;
} audio_i2s_state AUDIO_RAM;
#define audio audio_i2s_state

static uint32_t audio_i2s_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
static void audio_i2s_wake(void)
{
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR(audio.task, &wake); portYIELD_FROM_ISR(wake);
}
static void audio_i2s_error(I2S_Handle handle, int_fast16_t status, I2S_Transaction *tx)
{
    (void)handle; (void)status; (void)tx;
    if (audio.stats.running) { ++audio.stats.errors; ++audio.stats.underruns; audio.fault = 1; audio_i2s_wake(); }
}
static void audio_i2s_written(I2S_Handle handle, int_fast16_t status, I2S_Transaction *tx)
{
    (void)handle;
    if (!audio.stats.running || audio.fault) { return; }
    /* The callback's tx can still be DMA-owned: only its predecessor is safe. */
    I2S_Transaction *safe = (I2S_Transaction *)List_prev(&tx->queueElement);
    if (safe) {
        List_remove(&audio.writes, &safe->queueElement);
        List_put(&audio.free, &safe->queueElement);
        audio.completed = (uint32_t)safe->arg + AUDIO_I2S_FRAMES;
        audio.progress_ms = (uint32_t)xTaskGetTickCountFromISR() * portTICK_PERIOD_MS;
        if (audio.queued) { --audio.queued; }
        if (audio.queued < audio.stats.min_fill) { audio.stats.min_fill = audio.queued; }
    }
    if (status == I2S_ALL_TRANSACTIONS_SUCCESS) { ++audio.stats.underruns; audio.fault = 1; }
    audio_i2s_wake();
}
uint32_t audio_i2s_position(void)
{
    taskENTER_CRITICAL();
    uint32_t position = audio.completed;
    if (audio.stats.running && !audio.fault) {
        uint32_t extra = (uint32_t)((uint64_t)(audio_i2s_ms() - audio.progress_ms) * audio.stats.rate / 1000U);
        /* A completion-anchored estimate, bounded to one DMA transaction.
         * Queue depth is never mistaken for samples already heard. */
        if (extra > AUDIO_I2S_FRAMES) { extra = AUDIO_I2S_FRAMES; }
        position += extra;
    }
    if (position > audio.total) { position = audio.total; }
    taskEXIT_CRITICAL();
    return position;
}
static void audio_i2s_fill(I2S_Transaction *tx, uint32_t position)
{
    uint32_t start = prof_cycles();
    audio.source(audio.context, position, tx->bufPtr, AUDIO_I2S_FRAMES);
    uint32_t cycles = prof_cycles() - start;
    audio.stats.decode_cycles += cycles; ++audio.stats.fills;
    if (cycles > audio.stats.decode_max_cycles) { audio.stats.decode_max_cycles = cycles; }
    tx->arg = position;
}
static void audio_i2s_drain_begin(void)
{
    if (!audio.stats.running) { return; }
    taskENTER_CRITICAL();
    audio.stats.running = 0;
    I2SDisableInt(I2S_BASE, I2S_INT_ALL);
    audio.drain_ms = audio_i2s_ms(); audio.draining = 1;
    taskEXIT_CRITICAL();
}
static int audio_i2s_drain_done(void)
{
    if (!audio.draining) { return 1; }
    int busy = I2SGetOutPointerNext(I2S_BASE) || I2SGetOutPointer(I2S_BASE);
    if (busy && audio_i2s_ms() - audio.drain_ms < AUDIO_DRAIN_MS) { return 0; }
    if (!busy) { I2S_stopWrite(audio.handle); }
    /* Stop AIF before clearing PTR-NEXT; never spin in SDK stopWrite on fault. */
    I2S_stopClocks(audio.handle);
    if (busy) { ++audio.stats.drain_timeouts; I2SSetOutPointer(I2S_BASE, 0); }
    audio.draining = 0;
    return 1;
}
static void audio_i2s_prime(void)
{
    List_clearList(&audio.writes); List_clearList(&audio.free);
    uint32_t start = audio.completed;
    for (unsigned i = 0; i < AUDIO_I2S_RING; ++i) {
        I2S_Transaction *tx = &audio.tx[i];
        I2S_Transaction_init(tx); tx->bufPtr = audio_i2s_pcm[i]; tx->bufSize = sizeof(audio_i2s_pcm[i]);
        audio_i2s_fill(tx, start + i * AUDIO_I2S_FRAMES);
        List_put(&audio.writes, &tx->queueElement);
    }
    audio.queued = AUDIO_I2S_RING;
    audio.fault = 0; audio.stats.running = 1;
    audio.progress_ms = audio.healthy_ms = audio_i2s_ms();
    I2S_setWriteQueueHead(audio.handle, &audio.tx[0]);
    I2S_startClocks(audio.handle); I2S_startWrite(audio.handle);
}
static void audio_i2s_service(void)
{
    /* Stop from a confirmed completion, not interpolated/queued position.
     * This covers finite tones and tracks, including a padded final block. */
    if (audio.wanted && audio.completed >= audio.total) {
        audio.wanted = audio.recovering = audio.fault = 0;
        audio_i2s_drain_begin();
    }
    if (audio.request == 2) {
        audio.wanted = audio.recovering = 0;
        audio_i2s_drain_begin();
        if (audio_i2s_drain_done()) { audio.fault = audio.request = 0; xSemaphoreGive(audio.ack); }
        return;
    }
    if (audio.request == 1) {
        audio_i2s_prime(); audio.request = 0; xSemaphoreGive(audio.ack);
    }
    if (!audio.wanted) { (void)audio_i2s_drain_done(); return; }
    uint32_t now = audio_i2s_ms();
    if (audio.stats.running && !audio.fault && now - audio.progress_ms > 100) {
        ++audio.stats.underruns; audio.fault = 1;
    }
    if (audio.fault && audio.wanted && !audio.recovering) {
        audio_i2s_drain_begin(); audio.recovering = 1;
    }
    if (audio.recovering == 1 && audio_i2s_drain_done()) { audio.retry_ms = now; audio.recovering = 2; }
    if (audio.recovering == 2 && now - audio.retry_ms >= audio.backoff) {
        audio.recovering = 0; ++audio.stats.recoveries;
        audio.backoff = audio.backoff < 500 ? audio.backoff * 2U : 1000U;
        audio_i2s_prime();
    }
    if (!audio.stats.running || audio.fault) { return; }
    if (now - audio.healthy_ms >= 2000) { audio.backoff = 50; }
    for (unsigned i = 0; i < AUDIO_I2S_RING; ++i) {
        taskENTER_CRITICAL();
        I2S_Transaction *tx = (I2S_Transaction *)List_get(&audio.free);
        taskEXIT_CRITICAL();
        if (!tx || audio.fault) { break; }
        uint32_t position = (uint32_t)tx->arg + AUDIO_I2S_RING * AUDIO_I2S_FRAMES;
        audio_i2s_fill(tx, position);
        taskENTER_CRITICAL();
        if (!audio.fault) { List_put(&audio.writes, &tx->queueElement); ++audio.queued; }
        taskEXIT_CRITICAL();
    }
}
static void audio_i2s_task(void *context)
{
    (void)context;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
        audio_i2s_service();
    }
}
static void audio_i2s_cancel(void)
{
    /* The priority-1 owner cannot run inside a nonblocking priority-2 source
     * callback. Cancel the request and DMA before releasing borrowed data;
     * a delayed worker/ack must never restart an expired stack context. */
    taskENTER_CRITICAL();
    audio.request = audio.wanted = audio.recovering = audio.fault = 0;
    if (audio.stats.running || audio.draining) {
        audio.stats.running = 0;
        I2SDisableInt(I2S_BASE, I2S_INT_ALL);
        I2S_stopClocks(audio.handle);
        I2SSetOutPointer(I2S_BASE, 0);
    }
    audio.draining = 0;
    audio.source = NULL; audio.context = NULL;
    taskEXIT_CRITICAL();
}
static int audio_i2s_ack(const char *error)
{
    if (xSemaphoreTake(audio.ack, pdMS_TO_TICKS(AUDIO_ACK_MS)) == pdTRUE) { return 0; }
    audio_i2s_cancel();
    ++audio.stats.timeouts;
    cc35_console_write(error);
    return -1;
}
int audio_i2s_stop(void)
{
    if (!audio.task) { return 0; }
    /* Discard a late acknowledgement from a cancelled request. */
    (void)xSemaphoreTake(audio.ack, 0);
    audio.request = 2; xTaskNotifyGive(audio.task);
    if (audio_i2s_ack("AUDIO ERROR stop ack timeout (250 ms)\r\n")) { return -1; }
    /* Acknowledgement follows the DMA barrier and the last source callback. */
    audio.source = NULL; audio.context = NULL;
    return 0;
}
int audio_i2s_start(uint32_t rate, uint32_t samples, audio_i2s_source_t source, void *context)
{
    if ((rate != 22050 && rate != 44100) || !samples || !source || !prof_hz()) { return -1; }
    if (audio_i2s_stop()) { return -1; }
    if (!audio.task) {
        audio.ack = xSemaphoreCreateBinaryStatic(&audio.ack_storage);
        audio.task = xTaskCreateStatic(audio_i2s_task, "audio", 768, NULL, 2, audio.stack, &audio.tcb);
        if (!audio.task || !audio.ack) { return -1; }
        I2S_init();
    }
    if (audio.handle && audio.handle_rate != rate) {
        /* stopClocks only disables AIFDMACFG; OUTPTR is read-only and can
         * remain nonzero. SetOutPointer writes NEXT only. Never enter close's
         * unbounded IN/OUT current/next waits on such a stopped peripheral.
         * Same-rate starts reuse the handle just like automatic recovery. */
        if (I2SGetOutPointerNext(I2S_BASE) || I2SGetOutPointer(I2S_BASE) ||
            I2SGetInPointerNext(I2S_BASE) || I2SGetInPointer(I2S_BASE)) {
            cc35_console_write("AUDIO ERROR rate change: I2S pointers busy; retry current rate\r\n");
            return -1;
        }
        I2S_close(audio.handle); audio.handle = NULL;
    }
    if (!audio.handle) {
        I2S_Params p;
        I2S_Params_init(&p);
        p.samplingFrequency = rate; p.fixedBufferLength = AUDIO_I2S_FRAMES * 4U;
        p.afterWordPadding = 16; p.CCLKDivider = 0;
        p.SD0Use = I2S_SD0_DISABLED; p.SD0Channels = I2S_CHANNELS_NONE;
        p.SD1Use = I2S_SD1_OUTPUT; p.SD1Channels = I2S_CHANNELS_STEREO;
        p.writeCallback = audio_i2s_written; p.errorCallback = audio_i2s_error;
        audio.handle = I2S_open(CONFIG_I2S_AUDIO, &p);
        if (!audio.handle) { cc35_console_write("AUDIO ERROR open\r\n"); return -1; }
        audio.handle_rate = rate;
    }
    uint32_t timeouts = audio.stats.timeouts, drains = audio.stats.drain_timeouts;
    memset(&audio.stats, 0, sizeof(audio.stats));
    audio.stats.timeouts = timeouts; audio.stats.drain_timeouts = drains;
    audio.stats.rate = rate; audio.stats.min_fill = AUDIO_I2S_RING;
    audio.source = source; audio.context = context; audio.total = samples;
    audio.completed = audio.recovering = audio.draining = 0;
    audio.wanted = 1; audio.backoff = 50; audio.request = 1;
    xTaskNotifyGive(audio.task);
    return audio_i2s_ack("AUDIO ERROR start ack timeout (250 ms)\r\n");
}
void audio_i2s_stats(audio_i2s_stats_t *stats)
{
    taskENTER_CRITICAL(); *stats = audio.stats; taskEXIT_CRITICAL();
    stats->position = audio_i2s_position();
}
static void audio_i2s_tone(void *context, uint32_t position, int16_t *out, uint32_t frames)
{
    (void)context;
    for (uint32_t i = 0; i < frames; ++i) {
        uint32_t phase = (uint32_t)((uint64_t)(position + i) * audio.tone_hz * 65536U / audio.stats.rate) & 65535U;
        /* Quiet triangle, deterministic by sample position, no floating point. */
        int value = phase < 32768 ? (int)phase - 16384 : 49152 - (int)phase;
        int16_t sample = position + i < audio.total ? (int16_t)(value / 4) : 0;
        *out++ = sample; *out++ = sample;
    }
}
int audio_i2s_command(const char *line)
{
    char command[128], extra;
    unsigned long hz, ms;
    if (strlen(line) >= sizeof(command)) { return 0; }
    size_t i;
    for (i = 0; line[i]; ++i) { command[i] = (char)toupper((unsigned char)line[i]); }
    command[i] = 0;
    if (strncmp(command, "AUDIO ", 6)) { return 0; }
    if (!strcmp(command, "AUDIO STATUS")) {
        audio_i2s_stats_t s; audio_i2s_stats(&s);
        snprintf(audio_i2s_text, sizeof(audio_i2s_text), "AUDIO rate=%lu position=%lu running=%lu underruns=%lu min_ring=%lu errors=%lu recoveries=%lu timeouts=%lu drain_timeouts=%lu decode_max_us=%llu\r\n",
            (unsigned long)s.rate, (unsigned long)s.position, (unsigned long)s.running, (unsigned long)s.underruns,
            (unsigned long)s.min_fill, (unsigned long)s.errors, (unsigned long)s.recoveries,
            (unsigned long)s.timeouts, (unsigned long)s.drain_timeouts,
            (unsigned long long)(prof_hz() ? (uint64_t)s.decode_max_cycles * 1000000U / prof_hz() : 0));
        cc35_console_write(audio_i2s_text);
    } else if (sscanf(command, "AUDIO TONE %lu %lu %c", &hz, &ms, &extra) == 2 && hz && hz < 11025 && ms && ms <= 60000) {
        if (audio_i2s_stop()) { return 1; }
        audio.tone_hz = (uint32_t)hz;
        if (audio_i2s_start(22050, (uint32_t)((uint64_t)ms * 22050U / 1000U), audio_i2s_tone, NULL)) {
            cc35_console_write("AUDIO ERROR start\r\n");
        } else { cc35_console_write("AUDIO tone; stops after duration\r\n"); }
    } else if (!strcmp(command, "AUDIO STOP")) {
        if (!audio_i2s_stop()) { cc35_console_write("AUDIO stopped\r\n"); }
    }
    else { cc35_console_write("AUDIO STATUS | TONE <hz> <ms> | STOP\r\n"); }
    return 1;
}
