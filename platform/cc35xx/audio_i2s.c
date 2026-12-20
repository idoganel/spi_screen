/* I2SWFF3 pin/clock/queue ownership and bounded drain adapted from doom_cc35.
 * No mixer: sources generate one packed PCM16 stereo transaction at a time. */
#include "audio_i2s.h"
#if CC35_ERASE_AUDIO
#include "audio_erase.h"
#endif
#if defined(SPI_TARGET_CC35)
#include "sys_stats.h"
#else
#define sys_stats_audio(underruns, fill) ((void)0)
#endif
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
#include <ti/drivers/Power.h>
#include <ti/drivers/power/PowerWFF3.h>
#include <ti/drivers/utils/List.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(driverlib/i2s.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_i2s.h)
#if CC35_FLASH_RADIO_TEST && !defined(AUDIO_I2S_TIME_US)
#include DeviceFamily_constructPath(inc/hw_rtc.h)
#define AUDIO_I2S_TIME_US() HWREG(RTC_BASE + RTC_O_TIME1U)
#endif
#if CC35_ERASE_AUDIO == 2
#include DeviceFamily_constructPath(driverlib/interrupt.h)
#include DeviceFamily_constructPath(inc/hw_ints.h)
#endif

#define AUDIO_RAM __attribute__((section(".internalRAM.bss.audio"), aligned(8)))
#define AUDIO_ACK_MS 250U
#define AUDIO_DRAIN_MS 50U
#if CC35_OTA_INSTALL && CC35_SIV_OTA
/* The console and FWU worker both use the driver's synchronous request slot. */
static int audio_i2s_control_busy;

static int audio_i2s_control_enter(void)
{
    taskENTER_CRITICAL();
    int available = !audio_i2s_control_busy;
    if (available) { audio_i2s_control_busy = 1; }
    taskEXIT_CRITICAL();
    return available;
}

static void audio_i2s_control_leave(void)
{
    taskENTER_CRITICAL();
    audio_i2s_control_busy = 0;
    taskEXIT_CRITICAL();
}
#if !CC35_OTA_LITE
/* Product only (O1c): the A/V player starts and stops audio on its own. While the slot erase has the
 * audio paused, a new start would prime the ring under the masked erase, and the resume would prime
 * it a second time. Starts are refused (the player reports an audio error) until the resume. */
static volatile int audio_i2s_flash_paused;
#endif
#endif
#if CC35_ERASE_AUDIO == 2
_Static_assert(AUDIO_I2S_FRAMES == AUDIO_ERASE_DMA_FRAMES, "prime and IRQ block sizes must agree");
#else
static int16_t audio_i2s_pcm[AUDIO_I2S_RING][AUDIO_I2S_FRAMES * 2U] AUDIO_RAM;
#endif
/* Only the console owner formats diagnostics, never the refill task/ISR. */
static char audio_i2s_text[384] AUDIO_RAM;
#if !CC35_ERASE_AUDIO
_Static_assert(sizeof(audio_i2s_pcm) == 4096, "audited four-transaction DMEM ring");
#endif
static struct {
#if CC35_ERASE_AUDIO == 2
    I2S_Transaction prime_tx;
    uint32_t prime_frame, irq_completed;
#else
    I2S_Transaction tx[AUDIO_I2S_RING];
    List_List writes, free;
#endif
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
    uint32_t recovery_completed, recovery_active, clocks_started;
} audio_i2s_state AUDIO_RAM;
#define audio audio_i2s_state

#if CC35_FLASH_RADIO_TEST
static uint32_t audio_i2s_history_underruns, audio_i2s_history_recoveries, audio_i2s_history_errors;
static struct {
    uint64_t silent_us, session_begin_us;
    uint32_t off_since_us, off, session;
} audio_i2s_stress;
static void audio_i2s_tone(void *context, uint32_t position, int16_t *out, uint32_t frames);

static uint64_t audio_i2s_silent_us(void)
{
    return audio_i2s_stress.silent_us +
        (audio_i2s_stress.off ? (uint32_t)(AUDIO_I2S_TIME_US() - audio_i2s_stress.off_since_us) : 0);
}

static void audio_i2s_silence_end(void)
{
    taskENTER_CRITICAL();
    audio_i2s_stress.silent_us = audio_i2s_silent_us();
    audio_i2s_stress.off = 0;
    taskEXIT_CRITICAL();
}

void audio_i2s_health(audio_i2s_health_t *health)
{
    taskENTER_CRITICAL();
    health->silent_us = audio_i2s_silent_us();
    health->underruns = audio_i2s_history_underruns + audio.stats.underruns;
    health->recoveries = audio_i2s_history_recoveries + audio.stats.recoveries;
    health->errors = audio_i2s_history_errors + audio.stats.errors;
    health->min_ring = audio.stats.min_fill;
    health->session = audio_i2s_stress.session;
    health->streaming = audio.stats.running && !audio.fault &&
#if CC35_ERASE_AUDIO == 2
        !audio_erase_state.fault &&
#endif
        I2SGetOutPointer(I2S_BASE);
    taskEXIT_CRITICAL();
}
#endif
static uint32_t audio_i2s_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
#if CC35_ERASE_AUDIO
void audio_i2s_sector_restored(void)
{
    /* The SDK has restored XIP and BASEPRI. The higher-priority refill task
     * can now run before XMEM begins its next sector, even without a tick. */
    if (audio.stats.running) { xTaskNotifyGive(audio.task); }
}
#endif
#if CC35_ERASE_AUDIO == 2
static void audio_i2s_unused_callback(I2S_Handle handle, int_fast16_t status, I2S_Transaction *tx)
{
    (void)handle; (void)status; (void)tx;
}

static void audio_i2s_collect_irq(void)
{
    taskENTER_CRITICAL();
    uint32_t completed = audio_erase_state.ring.completed;
    uint32_t min_ring = audio_erase_state.ring.min_ring;
    if (completed != audio.irq_completed) {
        audio.irq_completed = completed;
        audio.completed = audio.prime_frame + completed * AUDIO_I2S_FRAMES;
        audio.stats.failed_recoveries = 0;
        audio.progress_ms = audio_i2s_ms();
        sys_stats_audio(0, min_ring);
    }
    if (min_ring < audio.stats.min_fill) { audio.stats.min_fill = min_ring; }
    if (audio_erase_state.fault && !audio.fault) {
        ++audio.stats.underruns;
        if (audio_erase_state.i2s_error) { ++audio.stats.errors; }
        sys_stats_audio(1, AUDIO_I2S_RING);
        audio.fault = 1;
    }
    taskEXIT_CRITICAL();
}
#else
static void audio_i2s_wake(void)
{
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR(audio.task, &wake); portYIELD_FROM_ISR(wake);
}
static void audio_i2s_error(I2S_Handle handle, int_fast16_t status, I2S_Transaction *tx)
{
    (void)handle; (void)status; (void)tx;
    if (audio.stats.running) { ++audio.stats.errors; ++audio.stats.underruns; sys_stats_audio(1, AUDIO_I2S_RING); audio.fault = 1; audio_i2s_wake(); }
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
        uint32_t completed = (uint32_t)safe->arg + AUDIO_I2S_FRAMES;
        if (completed > audio.completed) {
            audio.completed = completed;
            audio.stats.failed_recoveries = 0;
            audio.progress_ms = (uint32_t)xTaskGetTickCountFromISR() * portTICK_PERIOD_MS;
        }
        if (audio.queued) { --audio.queued; }
        if (audio.queued < audio.stats.min_fill) { audio.stats.min_fill = audio.queued; }
        sys_stats_audio(0, audio.queued);
    }
    if (status == I2S_ALL_TRANSACTIONS_SUCCESS) { ++audio.stats.underruns; sys_stats_audio(1, AUDIO_I2S_RING); audio.fault = 1; }
    audio_i2s_wake();
}
#endif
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
void audio_i2s_progress(uint32_t *completed, uint32_t *failed)
{
    taskENTER_CRITICAL();
    *completed = audio.completed; *failed = audio.stats.failed;
    taskEXIT_CRITICAL();
}
static void audio_i2s_clocks_stop(void)
{
    /* SDK start/stopClocks acquire/release DISALLOW_SLEEP unconditionally.
     * Track our ownership even while running=0 during a bounded drain. */
    if (audio.clocks_started) {
        I2S_stopClocks(audio.handle);
        audio.clocks_started = 0;
#if CC35_FLASH_RADIO_TEST
        /* RTC time continues across XMEM's masked ticks. Count the known
         * clock-off part of recovery, even during a status snapshot. */
        if (audio.recovering) {
            audio_i2s_stress.off_since_us = AUDIO_I2S_TIME_US();
            audio_i2s_stress.off = 1;
        }
#endif
    }
}
#if CC35_ERASE_AUDIO == 2
static void audio_i2s_fill(int16_t *pcm, uint32_t position)
#else
static void audio_i2s_fill(I2S_Transaction *tx, uint32_t position)
#endif
{
    uint32_t start = prof_cycles();
#if CC35_ERASE_AUDIO == 2
    audio.source(audio.context, position, pcm, AUDIO_I2S_FRAMES);
#else
    audio.source(audio.context, position, tx->bufPtr, AUDIO_I2S_FRAMES);
#endif
    uint32_t cycles = prof_cycles() - start;
    audio.stats.decode_cycles += cycles; ++audio.stats.fills;
    if (cycles > audio.stats.decode_max_cycles) { audio.stats.decode_max_cycles = cycles; }
#if CC35_ERASE_AUDIO != 2
    tx->arg = position;
#endif
}
static void audio_i2s_drain_begin(void)
{
    if (!audio.stats.running) { return; }
    taskENTER_CRITICAL();
    audio.stats.running = 0;
#if CC35_ERASE_AUDIO == 2
    audio_erase_state.running = 0;
#endif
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
    audio_i2s_clocks_stop();
    if (busy) { ++audio.stats.drain_timeouts; I2SSetOutPointer(I2S_BASE, 0); }
    audio.draining = 0;
    return 1;
}
static void audio_i2s_prime(void)
{
#if CC35_ERASE_AUDIO == 2
    audio.prime_frame = audio.completed;
    audio.irq_completed = 0;
    for (unsigned i = 0; i < AUDIO_I2S_RING; ++i) {
        audio_i2s_fill(audio_erase_pcm[i], audio.prime_frame + i * AUDIO_I2S_FRAMES);
    }
    /* The SDK primes two hardware blocks from this transaction. The RAM
     * vector takes over at the first DMA_OUT, without advancing SDK lists. */
    I2S_Transaction_init(&audio.prime_tx);
    audio.prime_tx.bufPtr = audio_erase_pcm[0];
    audio.prime_tx.bufSize = 2U * sizeof(audio_erase_pcm[0]);
    I2S_setWriteQueueHead(audio.handle, &audio.prime_tx);
    audio_erase_state.ring = audio_erase_ring_prime(AUDIO_I2S_RING);
    audio_erase_state.fault = audio_erase_state.i2s_error = 0;
    audio.fault = 0; audio.stats.running = 1;
    audio.progress_ms = audio.healthy_ms = audio_i2s_ms();
    I2S_startClocks(audio.handle); audio.clocks_started = 1;
#if CC35_FLASH_RADIO_TEST
    audio_i2s_silence_end();
#endif
    taskENTER_CRITICAL();
    audio_erase_state.running = 1;
    I2S_startWrite(audio.handle);
    taskEXIT_CRITICAL();
#else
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
    I2S_startClocks(audio.handle); audio.clocks_started = 1;
#if CC35_FLASH_RADIO_TEST
    audio_i2s_silence_end();
#endif
    I2S_startWrite(audio.handle);
#endif
}
static void audio_i2s_service(void)
{
#if CC35_ERASE_AUDIO == 2
    if (audio_erase_state.running) { audio_i2s_collect_irq(); }
#endif
    /* Stop from a confirmed completion, not interpolated/queued position.
     * This covers finite tones and tracks, including a padded final block. */
    if (audio.wanted && audio.completed >= audio.total) {
        audio.wanted = audio.recovering = audio.fault = 0;
        audio_i2s_drain_begin();
    }
    if (audio.request == 2) {
#if CC35_FLASH_RADIO_TEST
        audio_i2s_silence_end();
#endif
        audio.wanted = audio.recovering = 0;
        audio_i2s_drain_begin();
        if (audio_i2s_drain_done()) { audio.fault = audio.request = 0; xSemaphoreGive(audio.ack); }
        return;
    }
#if CC35_OTA_INSTALL && CC35_SIV_OTA
    if (audio.request == 3) {
#if CC35_FLASH_RADIO_TEST
        audio_i2s_silence_end();
#endif
        audio.recovering = 0;
        audio_i2s_drain_begin();
        if (audio_i2s_drain_done()) {
            audio.fault = 0;
            audio.request = 5;
            xSemaphoreGive(audio.ack);
        }
        /* Keep the source and completion position, but service no DMA until resumed. */
        return;
    }
    if (audio.request == 5) { return; }
    if (audio.request == 4) {
        if (audio.wanted) { audio_i2s_prime(); }
        audio.request = 0;
        xSemaphoreGive(audio.ack);
    }
#endif
    if (audio.request == 1) {
        audio_i2s_prime(); audio.request = 0; xSemaphoreGive(audio.ack);
    }
    if (!audio.wanted) { (void)audio_i2s_drain_done(); return; }
    uint32_t now = audio_i2s_ms();
    if (audio.stats.running && !audio.fault && now - audio.progress_ms > 100) {
        ++audio.stats.underruns; sys_stats_audio(1, AUDIO_I2S_RING); audio.fault = 1;
    }
    if (audio.fault && audio.wanted && !audio.recovering) {
        /* A retry succeeds only when DMA confirms a new completion. Fault /
         * prime transitions and interpolated position cannot clear failure. */
        if (audio.recovery_active && audio.completed == audio.recovery_completed) {
            ++audio.stats.failed_recoveries;
        }
        audio.recovery_active = 0;
        audio_i2s_drain_begin(); audio.recovering = 1;
        if (audio.stats.failed_recoveries >= AUDIO_I2S_FAILED_RECOVERIES
#if CC35_FLASH_RADIO_TEST
            && audio.source != audio_i2s_tone
#endif
        ) {
            audio.stats.failed = 1;
            audio.wanted = audio.recovering = 0;
            /* No documented SDK peripheral reset clears a wedged OUTPTR.
             * Stop retries until a device reset; the owner reports the error. */
            return;
        }
    }
    if (audio.recovering == 1 && audio_i2s_drain_done()) { audio.retry_ms = now; audio.recovering = 2; }
    if (audio.recovering == 2 && now - audio.retry_ms >= audio.backoff) {
        audio.recovering = 0; ++audio.stats.recoveries;
        audio.backoff = audio.backoff < 500 ? audio.backoff * 2U : 1000U;
        audio.recovery_completed = audio.completed; audio.recovery_active = 1;
        audio_i2s_prime();
    }
    if (!audio.stats.running || audio.fault) { return; }
    if (now - audio.healthy_ms >= 2000) { audio.backoff = 50; }
#if CC35_ERASE_AUDIO == 2
    /* Only completed blocks are reusable. Publish the producer index after
     * the decoded PCM is in DMEM, even if an interrupt arrives during decode. */
    for (unsigned i = 0; i < AUDIO_I2S_RING && !audio_erase_state.fault; ++i) {
        uint32_t produced = audio_erase_state.ring.produced;
        if (produced - audio_erase_state.ring.completed >= AUDIO_I2S_RING) { break; }
        audio_i2s_fill(audio_erase_pcm[produced % AUDIO_I2S_RING],
                       audio.prime_frame + produced * AUDIO_I2S_FRAMES);
        __DMB();
        audio_erase_state.ring.produced = produced + 1;
    }
#else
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
#endif
}
static TickType_t audio_i2s_wait_ticks(void)
{
    /* running clears before the DMA drain. Keep the watchdog, retry and
     * drain cadence until both the hardware and the owner are idle. */
    return audio.request || audio.wanted || audio.stats.running || audio.draining ||
           audio.recovering || audio.clocks_started ? pdMS_TO_TICKS(1) : portMAX_DELAY;
}

static void audio_i2s_task(void *context)
{
    (void)context;
    for (;;) {
        /* Requests publish their state before giving. A give between the
         * idle check and the take remains pending, even on the first start. */
        ulTaskNotifyTake(pdTRUE, audio_i2s_wait_ticks());
        audio_i2s_service();
    }
}
static void audio_i2s_cancel(void)
{
    /* The priority-1 owner cannot run inside a nonblocking priority-2 source
     * callback. Cancel the request and DMA before releasing borrowed data;
     * a delayed worker/ack must never restart an expired stack context. */
    taskENTER_CRITICAL();
#if CC35_FLASH_RADIO_TEST
    audio_i2s_silence_end();
#endif
    audio.request = audio.wanted = audio.recovering = audio.fault = 0;
    if (audio.stats.running || audio.draining) {
        audio.stats.running = 0;
#if CC35_ERASE_AUDIO == 2
        audio_erase_state.running = 0;
#endif
        I2SDisableInt(I2S_BASE, I2S_INT_ALL);
        audio_i2s_clocks_stop();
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
#if CC35_OTA_INSTALL && CC35_SIV_OTA
int audio_i2s_pause_for_flash(void)
{
    uint32_t start = audio_i2s_ms();
    while (!audio_i2s_control_enter()) {
        if (audio_i2s_ms() - start >= 2 * AUDIO_ACK_MS) { return -1; }
        vTaskDelay(1);
    }
    if (!audio.task) { return 0; }
#if !CC35_OTA_LITE
    audio_i2s_flash_paused = 1;
#endif
    (void)xSemaphoreTake(audio.ack, 0);
    audio.request = 3;
    xTaskNotifyGive(audio.task);
    if (!audio_i2s_ack("AUDIO ERROR pause ack timeout\r\n")) { return 0; }
#if !CC35_OTA_LITE
    audio_i2s_flash_paused = 0;
#endif
    audio_i2s_control_leave();
    return -1;
}

void audio_i2s_resume_after_flash(void)
{
#if !CC35_OTA_LITE
    audio_i2s_flash_paused = 0;
#endif
    if (audio.task) {
        (void)xSemaphoreTake(audio.ack, 0);
        audio.request = 4;
        xTaskNotifyGive(audio.task);
        (void)audio_i2s_ack("AUDIO ERROR resume ack timeout\r\n");
    }
    audio_i2s_control_leave();
}
#endif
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
#if CC35_OTA_INSTALL && CC35_SIV_OTA && !CC35_OTA_LITE
    if (audio_i2s_flash_paused) { return -1; }
#endif
    if (audio_i2s_stop()) { return -1; }
    if (audio.stats.failed) {
        cc35_console_write("AUDIO ERROR recovery exhausted; device RESET required\r\n");
        return -1;
    }
    if (!audio.task) {
        audio.ack = xSemaphoreCreateBinaryStatic(&audio.ack_storage);
        audio.task = xTaskCreateStatic(audio_i2s_task, "audio", 768, NULL, CC35_PRIO_AUDIO, audio.stack, &audio.tcb);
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
            audio.stats.failed = 1;
            cc35_console_write("AUDIO ERROR I2S pointers busy after drain; device RESET required\r\n");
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
#if CC35_ERASE_AUDIO == 2
        p.writeCallback = audio_i2s_unused_callback; p.errorCallback = audio_i2s_unused_callback;
#else
        p.writeCallback = audio_i2s_written; p.errorCallback = audio_i2s_error;
#endif
        audio.handle = I2S_open(CONFIG_I2S_AUDIO, &p);
        if (!audio.handle) { cc35_console_write("AUDIO ERROR open\r\n"); return -1; }
#if CC35_ERASE_AUDIO == 2
        IntRegister(INT_I2S_IRQ_REQ, audio_erase_irq);
#endif
        audio.handle_rate = rate;
    }
    uint32_t timeouts = audio.stats.timeouts, drains = audio.stats.drain_timeouts;
#if CC35_FLASH_RADIO_TEST
    taskENTER_CRITICAL();
    audio_i2s_history_underruns += audio.stats.underruns;
    audio_i2s_history_recoveries += audio.stats.recoveries;
    audio_i2s_history_errors += audio.stats.errors;
    audio_i2s_stress.session_begin_us = audio_i2s_stress.silent_us;
    ++audio_i2s_stress.session;
#endif
    memset(&audio.stats, 0, sizeof(audio.stats));
#if CC35_FLASH_RADIO_TEST
    taskEXIT_CRITICAL();
#endif
    audio.stats.timeouts = timeouts; audio.stats.drain_timeouts = drains;
    audio.stats.rate = rate; audio.stats.min_fill = AUDIO_I2S_RING;
    audio.source = source; audio.context = context; audio.total = samples;
    audio.completed = audio.recovering = audio.draining = 0;
    audio.recovery_active = 0;
    audio.wanted = 1; audio.backoff = 50; audio.request = 1;
    xTaskNotifyGive(audio.task);
    return audio_i2s_ack("AUDIO ERROR start ack timeout (250 ms)\r\n");
}
void audio_i2s_stats(audio_i2s_stats_t *stats)
{
    taskENTER_CRITICAL();
    *stats = audio.stats;
    stats->position = audio_i2s_position();
    stats->completed = audio.completed;
    stats->sleep_owned = audio.clocks_started;
    stats->sleep_constraints = (uint32_t)Power_getConstraintCount(PowerWFF3_DISALLOW_SLEEP);
    stats->dependency = (uint32_t)Power_getDependencyCount(PowerWFF3_PERIPH_I2S);
    if (audio.handle) {
        stats->out_current = I2SGetOutPointer(I2S_BASE);
        stats->out_next = I2SGetOutPointerNext(I2S_BASE);
        stats->clkcfg = HWREG(I2S_BASE + I2S_O_CLKCFG);
        stats->dma_config = HWREG(I2S_BASE + I2S_O_AIFDMACFG);
        stats->irq_flags = I2SIntStatus(I2S_BASE, false);
        stats->wclk = HWREG(I2S_BASE + I2S_O_STMPWCNT);
    }
    taskEXIT_CRITICAL();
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
        snprintf(audio_i2s_text, sizeof(audio_i2s_text), "AUDIO completed=%lu failed_recoveries=%lu failed=%lu out_current=0x%08lx out_next=0x%08lx clkcfg=0x%08lx dma_config=0x%08lx irq=0x%08lx wclk=%lu sleep_owned=%lu sleep_constraints=%lu dependency=%lu\r\n",
            (unsigned long)s.completed, (unsigned long)s.failed_recoveries, (unsigned long)s.failed,
            (unsigned long)s.out_current, (unsigned long)s.out_next, (unsigned long)s.clkcfg,
            (unsigned long)s.dma_config, (unsigned long)s.irq_flags, (unsigned long)s.wclk,
            (unsigned long)s.sleep_owned, (unsigned long)s.sleep_constraints, (unsigned long)s.dependency);
        cc35_console_write(audio_i2s_text);
#if CC35_FLASH_RADIO_TEST
        taskENTER_CRITICAL();
        uint64_t silent_us = audio_i2s_silent_us() - audio_i2s_stress.session_begin_us;
        taskEXIT_CRITICAL();
        snprintf(audio_i2s_text, sizeof(audio_i2s_text), "AUDIO silent_ms=%llu\r\n",
                 (unsigned long long)(silent_us / 1000U));
        cc35_console_write(audio_i2s_text);
#endif
#if CC35_ERASE_AUDIO == 2
        audio_erase_status_t erase;
        audio_erase_status(&erase);
        memcpy(audio_i2s_text, "AUDIO", 5);
        int n = audio_erase_format_status(audio_i2s_text + 5, sizeof(audio_i2s_text) - 7, &erase);
        if (n) {
            memcpy(audio_i2s_text + 5 + n, "\r\n", 3);
            cc35_console_write(audio_i2s_text);
        }
#endif
    } else if (sscanf(command, "AUDIO TONE %lu %lu %c", &hz, &ms, &extra) == 2 && hz && hz < 11025 && ms && ms <= 60000) {
#if CC35_OTA_INSTALL && CC35_SIV_OTA
        if (!audio_i2s_control_enter()) { cc35_console_write("AUDIO BUSY\r\n"); return 1; }
        int stopped = audio_i2s_stop();
        if (!stopped) {
#else
        if (audio_i2s_stop()) { return 1; }
#endif
            audio.tone_hz = (uint32_t)hz;
            if (audio_i2s_start(22050, (uint32_t)((uint64_t)ms * 22050U / 1000U), audio_i2s_tone, NULL)) {
                cc35_console_write("AUDIO ERROR start\r\n");
            } else { cc35_console_write("AUDIO tone; stops after duration\r\n"); }
#if CC35_OTA_INSTALL && CC35_SIV_OTA
        }
        audio_i2s_control_leave();
#endif
    } else if (!strcmp(command, "AUDIO STOP")) {
#if CC35_OTA_INSTALL && CC35_SIV_OTA
        if (!audio_i2s_control_enter()) { cc35_console_write("AUDIO BUSY\r\n"); return 1; }
#endif
        if (!audio_i2s_stop()) { cc35_console_write("AUDIO stopped\r\n"); }
#if CC35_OTA_INSTALL && CC35_SIV_OTA
        audio_i2s_control_leave();
#endif
    } else if (!strcmp(command, "AUDIO RESET")) {
        cc35_console_write("AUDIO ERROR no supported peripheral reset; device RESET required\r\n");
    }
    else { cc35_console_write("AUDIO STATUS | TONE <hz> <ms> | STOP\r\n"); }
    return 1;
}
