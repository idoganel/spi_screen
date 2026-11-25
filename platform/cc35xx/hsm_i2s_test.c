#include "hsm_i2s_test.h"
#include "hsm_i2s_core.h"
#include "hsm_i2s_vectors.h"
#include "asset_pack.h"
#include "asset_player.h"
#include "audio_i2s.h"
#include "bringup.h"
#include "idle.h"
#include "lcd_buffers.h"
#include "lvport.h"
#include "prof.h"
#include "st7789.h"
#include "ti_drivers_config.h"
#if CC35_WIFI
#include "asset_service.h"
#include "wifi.h"
#endif
#if CC35_FLASH_RADIO_TEST
#include "flash_stress.h"
#endif

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <FreeRTOS.h>
#include <task.h>
#include <ti/drivers/AESCMAC.h>
#include <ti/drivers/AESCTR.h>
#include <ti/drivers/Power.h>
#include <ti/drivers/RNG.h>
#include <ti/drivers/SHA2.h>
#include <ti/drivers/cryptoutils/cryptokey/CryptoKeyPlaintext.h>
#include <ti/drivers/cryptoutils/hsm/HSMXXF3.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(inc/hw_i2s.h)

#define HSM_I2S_RAM __attribute__((section(".internalRAM.bss.hsmi2s"), aligned(8)))
enum { HSM_I2S_STACK = 3072, HSM_I2S_SLOT_MS = 10, HSM_I2S_WORK_US = 8000 };
enum { HSM_I2S_IRQ_MASK = I2S_IRQFLAGS_PTRERR_M | I2S_IRQFLAGS_BUSERR_M |
                         I2S_IRQFLAGS_WCLKERR_M | I2S_IRQFLAGS_WCLKTOUT_M };
_Static_assert(ST7789_BAND_PIXELS * sizeof(uint16_t) >= 4096, "HSM DMA borrows two DMEM bands");

typedef enum { HSM_I2S_IDLE, HSM_I2S_PREP, HSM_I2S_PLAY, HSM_I2S_DRAIN } hsm_i2s_phase_t;
typedef struct {
    uint32_t ops[4], tokens, token_errors, errors, mismatches, timeouts, max_us, slots, overruns;
    uint64_t bytes;
    int rc;
} hsm_i2s_work_t;
typedef struct { uint32_t seconds, duty_pct; bool clean; } hsm_i2s_control_t;

static struct {
    StackType_t stack[HSM_I2S_STACK / sizeof(StackType_t)];
    StaticTask_t tcb;
    TaskHandle_t task;
    AESCMAC_Handle cmac;
    AESCTR_Handle ctr;
    SHA2_Handle sha;
    RNG_Handle rng;
    uint8_t *input, *output;
    _Alignas(4) uint8_t key[16], counter[16];
    hsm_i2s_work_t work;
    hsm_i2s_watch_t watch;
    hsm_i2s_case_t config;
    bool in_use, ready, stop, prepare;
} hsm_i2s_worker HSM_I2S_RAM;

/* Only the console task owns run transitions and writes UART. */
static struct {
    hsm_i2s_case_t config;
    hsm_i2s_counters_t baseline, delta;
    hsm_i2s_control_t none, cpu[2];
    uint32_t started, elapsed, failed, min_fill, lcd_frames, lcd_errors;
    uint64_t worker_start, worker_us;
    unsigned index;
    int display_was_paused;
    hsm_i2s_phase_t phase;
    hsm_i2s_end_t end;
    hsm_i2s_verdict_t worst;
    bool suite, stop, started_audio, audio_error, policy, quarantined, worker_dead;
} hsm_i2s_run HSM_I2S_RAM;
static volatile uint32_t hsm_i2s_irq HSM_I2S_RAM;

static uint32_t hsm_i2s_ms(void)
{
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

void hsm_i2s_irq_seen(uint32_t flags)
{
    hsm_i2s_irq |= flags & HSM_I2S_IRQ_MASK;
}

void hsm_i2s_token_result(int status)
{
    if (xTaskGetCurrentTaskHandle() != hsm_i2s_worker.task || !hsm_i2s_worker.watch.pending) { return; }
    if (status < 0) { ++hsm_i2s_worker.work.timeouts; }
    else {
        ++hsm_i2s_worker.work.tokens;
        if (status) { ++hsm_i2s_worker.work.token_errors; }
    }
}

static int hsm_i2s_open(void)
{
    AESCMAC_Params cmac;
    AESCTR_Params ctr;
    SHA2_Params sha;
    RNG_Params rng;
    AESCMAC_init();
    AESCTR_init();
    SHA2_init();
    RNG_init();
    if (HSMXXF3_init() != HSMXXF3_STATUS_SUCCESS) { return -1; }
    AESCMAC_Params_init(&cmac);
    cmac.returnBehavior = AESCMAC_RETURN_BEHAVIOR_POLLING;
    AESCTR_Params_init(&ctr);
    ctr.returnBehavior = AESCTR_RETURN_BEHAVIOR_POLLING;
    SHA2_Params_init(&sha);
    sha.returnBehavior = SHA2_RETURN_BEHAVIOR_POLLING;
    sha.hashType = SHA2_HASH_TYPE_256;
    RNG_Params_init(&rng);
    rng.timeout = SemaphoreP_NO_WAIT;
    hsm_i2s_worker.cmac = AESCMAC_open(CONFIG_HSMI2S_CMAC, &cmac);
    hsm_i2s_worker.ctr = AESCTR_open(CONFIG_HSMI2S_CTR, &ctr);
    hsm_i2s_worker.sha = SHA2_open(CONFIG_HSMI2S_SHA, &sha);
    hsm_i2s_worker.rng = RNG_open(CONFIG_HSMI2S_RNG, &rng);
    if (hsm_i2s_worker.cmac && hsm_i2s_worker.ctr && hsm_i2s_worker.sha && hsm_i2s_worker.rng) { return 0; }
    if (hsm_i2s_worker.cmac) { AESCMAC_close(hsm_i2s_worker.cmac); }
    if (hsm_i2s_worker.ctr) { AESCTR_close(hsm_i2s_worker.ctr); }
    if (hsm_i2s_worker.sha) { SHA2_close(hsm_i2s_worker.sha); }
    if (hsm_i2s_worker.rng) { RNG_close(hsm_i2s_worker.rng); }
    return -1;
}

static int hsm_i2s_execute(hsm_i2s_load_t load, const hsm_i2s_case_t *config, bool *mismatch)
{
    const size_t bytes = config->bytes;
    const unsigned index = bytes == 64 ? 0U : bytes == 1024 ? 1U : 2U;
    uint8_t *const input = hsm_i2s_worker.input;
    uint8_t *const output = hsm_i2s_worker.output;
    const uint8_t *expected = NULL;
    size_t output_size = bytes;
    CryptoKey key;
    int rc;

    memset(output, 0xa5, bytes);
    if (load != HSM_I2S_RNG &&
        CryptoKeyPlaintextHSM_initKey(&key, hsm_i2s_worker.key, sizeof(hsm_i2s_worker.key))) { return -1; }
    switch (load) {
    case HSM_I2S_CMAC: {
        AESCMAC_Operation op;
        AESCMAC_Operation_init(&op);
        op.input = input;
        op.inputLength = bytes;
        op.mac = output;
        op.macLength = 16;
        rc = AESCMAC_oneStepSign(hsm_i2s_worker.cmac, &op, &key);
        expected = hsm_i2s_cmac_answer[index];
        output_size = 16;
        break;
    }
    case HSM_I2S_CTR: {
        AESCTR_OneStepOperation op;
        AESCTR_OneStepOperation_init(&op);
        op.key = &key;
        op.input = input;
        op.output = output;
        op.inputLength = bytes;
        op.initialCounter = hsm_i2s_worker.counter;
        rc = AESCTR_oneStepEncrypt(hsm_i2s_worker.ctr, &op);
        if (!rc) {
            /* Per-window known answers cover the full output while keeping
             * the normal signed-slot headroom for the opt-in image. */
            for (size_t n = 0; n < bytes / 64U; ++n) {
                if (asset_crc32(output + n * 64U, 64U) != hsm_i2s_ctr_crc[n]) { *mismatch = true; }
            }
        }
        return rc;
    }
    case HSM_I2S_SHA:
        if (config->load == HSM_I2S_MIX) {
            /* Exercise the SHA driver's cited volatile key-load path too. */
            rc = SHA2_hmac(hsm_i2s_worker.sha, &key, input, bytes, output);
            expected = hsm_i2s_hmac_answer[index];
        } else {
            rc = SHA2_hashData(hsm_i2s_worker.sha, input, bytes, output);
            expected = hsm_i2s_sha_answer[index];
        }
        output_size = 32;
        break;
    case HSM_I2S_RNG:
        rc = RNG_getRandomBits(hsm_i2s_worker.rng, output, bytes * 8U);
        break;
    default:
        return -1;
    }
    if (!rc && expected) { *mismatch = memcmp(output, expected, output_size) != 0; }
    if (!rc && !expected) {
        uint8_t difference = 0;
        for (size_t n = 1; n < bytes; ++n) { difference |= output[n] ^ output[0]; }
        *mismatch = difference == 0;
    }
    return rc;
}

static void hsm_i2s_watch_start(void)
{
    taskENTER_CRITICAL();
    hsm_i2s_worker.watch = (hsm_i2s_watch_t){true, hsm_i2s_ms()};
    taskEXIT_CRITICAL();
}

static void hsm_i2s_watch_end(uint32_t old_timeouts)
{
    if (hsm_i2s_worker.work.timeouts == old_timeouts &&
        hsm_i2s_watch_expired(hsm_i2s_ms(), hsm_i2s_worker.watch)) {
        ++hsm_i2s_worker.work.timeouts;
    }
    hsm_i2s_worker.watch.pending = false;
}

static void hsm_i2s_worker_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const hsm_i2s_case_t config = hsm_i2s_worker.config;
        hsm_i2s_work_t *w = &hsm_i2s_worker.work;
        if (hsm_i2s_worker.prepare) {
            hsm_i2s_watch_start();
            int rc = hsm_i2s_open();
            taskENTER_CRITICAL();
            hsm_i2s_watch_end(0);
            w->rc = rc;
            if (rc || w->timeouts) { ++w->errors; }
            hsm_i2s_worker.ready = !rc && !w->timeouts;
            hsm_i2s_worker.in_use = false;
            taskEXIT_CRITICAL();
            continue;
        }
        TickType_t wake = xTaskGetTickCount();
        uint32_t op = 0;
        for (;;) {
            taskENTER_CRITICAL();
            bool stop = hsm_i2s_worker.stop || w->timeouts != 0;
            taskEXIT_CRITICAL();
            if (stop) { break; }

            /* Operations run back to back for the whole busy interval, as in
             * a real decryption. One per slot would leave the HSM mostly idle
             * and a clean result would prove little. CPU spins as long. */
            const uint32_t cycles = prof_cycles();
            const uint32_t work_cycles = (prof_hz() / 1000000U) * HSM_I2S_WORK_US;
            do {
                if (config.load < HSM_I2S_CMAC) { continue; }
                hsm_i2s_load_t kind = hsm_i2s_operation(config.load, op++);
                const uint32_t tokens = w->tokens, token_errors = w->token_errors, timeouts = w->timeouts;
                bool mismatch = false;
                uint64_t before = prof_runtime_ticks();
                hsm_i2s_watch_start();
                int rc = hsm_i2s_execute(kind, &config, &mismatch);
                uint32_t us = (uint32_t)((prof_runtime_ticks() - before) * 8U);
                taskENTER_CRITICAL();
                hsm_i2s_watch_end(timeouts);
                if (rc || w->tokens == tokens || w->token_errors != token_errors || w->timeouts != timeouts) {
                    ++w->errors;
                    w->rc = rc;
                }
                if (!rc && w->tokens != tokens && w->timeouts == timeouts) {
                    ++w->ops[kind - HSM_I2S_CMAC];
                    w->bytes += config.bytes;
                }
                if (mismatch) { ++w->mismatches; }
                if (us > w->max_us) { w->max_us = us; }
                taskEXIT_CRITICAL();
                if (w->timeouts != timeouts) { break; }
            } while (prof_cycles() - cycles < work_cycles);
            const bool overrun = prof_cycles() - cycles > (prof_hz() / 1000U) * HSM_I2S_SLOT_MS;
            taskENTER_CRITICAL();
            ++w->slots;
            if (overrun) { ++w->overruns; }
            taskEXIT_CRITICAL();
            if (xTaskDelayUntil(&wake, pdMS_TO_TICKS(HSM_I2S_SLOT_MS)) == pdFALSE) {
                /* Avoid catch-up bursts after a slow SDK call. */
                vTaskDelay(1);
                wake = xTaskGetTickCount();
            }
        }
        taskENTER_CRITICAL();
        hsm_i2s_worker.in_use = false;
        taskEXIT_CRITICAL();
    }
}

static hsm_i2s_work_t hsm_i2s_work_snapshot(bool *in_use, hsm_i2s_watch_t *watch)
{
    hsm_i2s_work_t work;
    taskENTER_CRITICAL();
    work = hsm_i2s_worker.work;
    *in_use = hsm_i2s_worker.in_use;
    *watch = hsm_i2s_worker.watch;
    taskEXIT_CRITICAL();
    return work;
}

static void hsm_i2s_kick(bool prepare)
{
    taskENTER_CRITICAL();
    hsm_i2s_worker.config = hsm_i2s_run.config;
    hsm_i2s_worker.prepare = prepare;
    hsm_i2s_worker.in_use = true;
    hsm_i2s_worker.stop = false;
    taskEXIT_CRITICAL();
    xTaskNotifyGive(hsm_i2s_worker.task);
}

static uint64_t hsm_i2s_worker_ticks(void)
{
    TaskStatus_t task;
    vTaskGetInfo(hsm_i2s_worker.task, &task, pdFALSE, eInvalid);
    return task.ulRunTimeCounter;
}

static void hsm_i2s_tone(void *arg, uint32_t position, int16_t *out, uint32_t frames)
{
    (void)arg;
    /* 441 frames contain exactly ten cycles. The integer period avoids
     * floating point or a 64-bit division in the audio refill task. */
    uint32_t phase = position % 441U * 10U % 441U;
    for (uint32_t n = 0; n < frames; ++n) {
        int16_t sample = (int16_t)(phase <= 220 ? (int)phase * 32 - 3520 : 10592 - (int)phase * 32);
        *out++ = sample;
        *out++ = sample;
        phase += 10;
        if (phase >= 441) { phase -= 441; }
    }
}

static hsm_i2s_counters_t hsm_i2s_counters(const audio_i2s_stats_t *audio)
{
    hsm_i2s_counters_t counters = {
        audio->completed, audio->underruns, audio->recoveries, audio->errors,
        audio->timeouts, audio->drain_timeouts, 0, 0, cc35_idle_ticks(),
    };
    if (hsm_i2s_run.config.lcd) {
        st7789_recovery_t recovery;
        st7789_dma_status_t dma;
        st7789_timeouts(&recovery, NULL);
        st7789_dma_status(&dma);
        counters.lcd_timeouts = recovery.timeouts;
        counters.lcd_cancels = dma.cancels;
    }
    return counters;
}

static void hsm_i2s_play(bool start)
{
    audio_i2s_stats_t before;
    audio_i2s_stats(&before);
    hsm_i2s_run.baseline = hsm_i2s_counters(&before);
    hsm_i2s_run.started = hsm_i2s_ms();
    hsm_i2s_run.worker_start = hsm_i2s_worker_ticks();
    hsm_i2s_irq = 0;
    hsm_i2s_run.phase = HSM_I2S_PLAY;
    if (!start) { return; }
    if (audio_i2s_start(HSM_I2S_RATE, UINT32_MAX, hsm_i2s_tone, NULL)) {
        hsm_i2s_run.audio_error = true;
        return;
    }
    hsm_i2s_run.started_audio = true;
    hsm_i2s_run.started = hsm_i2s_ms();
    hsm_i2s_run.baseline.idle_ticks = cc35_idle_ticks();
    /* Audio start resets its per-play counters. Keep the previous values
     * for the two lifetime timeout counters, which start deliberately keeps. */
    hsm_i2s_run.baseline.samples = hsm_i2s_run.baseline.underruns = 0;
    hsm_i2s_run.baseline.recoveries = hsm_i2s_run.baseline.errors = 0;
    if ((hsm_i2s_run.config.load == HSM_I2S_CPU && !hsm_i2s_run.worker_dead) ||
        (hsm_i2s_run.config.load >= HSM_I2S_CMAC && hsm_i2s_worker.ready && !hsm_i2s_run.quarantined)) {
        hsm_i2s_kick(false);
    }
}

static void hsm_i2s_start_case(void)
{
    hsm_i2s_run.elapsed = hsm_i2s_run.failed = hsm_i2s_run.min_fill = 0;
    hsm_i2s_run.lcd_frames = hsm_i2s_run.lcd_errors = 0;
    hsm_i2s_run.started_audio = hsm_i2s_run.audio_error = false;
    hsm_i2s_run.end = HSM_I2S_CONTINUE;
    hsm_i2s_worker.work = (hsm_i2s_work_t){0};
    if (hsm_i2s_run.config.load >= HSM_I2S_CMAC) {
        if (hsm_i2s_run.quarantined) { hsm_i2s_worker.work.errors = 1; }
        else if (!hsm_i2s_worker.ready) {
            hsm_i2s_run.phase = HSM_I2S_PREP;
            hsm_i2s_kick(true);
            return;
        }
    }
    hsm_i2s_play(true);
}

static void hsm_i2s_quarantine(bool watchdog)
{
    /* Keep buffers and policy owned until RESET. A late DMA token may still
     * hold those addresses. The console remains usable and owns the case. */
    if (watchdog) {
        vTaskSuspend(hsm_i2s_worker.task);
        ++hsm_i2s_worker.work.timeouts;
        ++hsm_i2s_worker.work.errors;
        hsm_i2s_run.worker_dead = true;
    }
    hsm_i2s_worker.watch.pending = false;
    hsm_i2s_worker.in_use = false;
    hsm_i2s_run.quarantined = true;
    hsm_i2s_run.end = HSM_I2S_HSM_TIMEOUT;
}

static void hsm_i2s_drain(hsm_i2s_end_t end)
{
    audio_i2s_stats_t audio;
    uint32_t idle_ticks = cc35_idle_ticks();
    taskENTER_CRITICAL();
    hsm_i2s_worker.stop = true;
    taskEXIT_CRITICAL();
    hsm_i2s_run.end = end;
    hsm_i2s_run.elapsed = hsm_i2s_ms() - hsm_i2s_run.started;
    hsm_i2s_run.worker_us = (hsm_i2s_worker_ticks() - hsm_i2s_run.worker_start) * 8U;
    if (hsm_i2s_run.started_audio) {
        audio_i2s_stats(&audio);
        taskENTER_CRITICAL();
        hsm_i2s_irq_seen(audio.irq_flags);
        taskEXIT_CRITICAL();
        if (audio_i2s_stop()) { hsm_i2s_run.audio_error = true; }
    }
    audio_i2s_stats(&audio);
    hsm_i2s_run.delta = hsm_i2s_delta(hsm_i2s_run.baseline, hsm_i2s_counters(&audio));
    hsm_i2s_run.delta.idle_ticks = idle_ticks - hsm_i2s_run.baseline.idle_ticks;
    if (!hsm_i2s_run.started_audio) {
        hsm_i2s_run.delta.samples = hsm_i2s_run.delta.underruns = 0;
        hsm_i2s_run.delta.recoveries = hsm_i2s_run.delta.errors = 0;
    }
    hsm_i2s_run.failed = audio.failed;
    hsm_i2s_run.min_fill = hsm_i2s_run.started_audio ? audio.min_fill : 0;
    hsm_i2s_run.phase = HSM_I2S_DRAIN;
}

static void hsm_i2s_report(const hsm_i2s_work_t *w)
{
    static const char *const ends[] = {"start_error", "elapsed", "audio_latch", "stop", "hsm_timeout"};
    /* Console task only; too long for its stack. */
    static char line[720] HSM_I2S_RAM;
    const hsm_i2s_case_t c = hsm_i2s_run.config;
    const hsm_i2s_counters_t d = hsm_i2s_run.delta;
    const uint32_t ops = w->ops[0] + w->ops[1] + w->ops[2] + w->ops[3];
    const uint32_t expected = (uint32_t)((uint64_t)hsm_i2s_run.elapsed * HSM_I2S_RATE / 1000U);
    const uint32_t irq = hsm_i2s_irq;
    const uint32_t idle_ms = d.idle_ticks * portTICK_PERIOD_MS;
    const uint32_t idle = hsm_i2s_run.elapsed ? 100U * idle_ms / hsm_i2s_run.elapsed : 0;
    const uint32_t duty = hsm_i2s_run.elapsed ? (uint32_t)(hsm_i2s_run.worker_us / (10U * hsm_i2s_run.elapsed)) : 0;
    const bool completed = hsm_i2s_run.end == HSM_I2S_DEADLINE;
    bool hsm_fault = c.load >= HSM_I2S_CMAC &&
        (w->errors || w->mismatches || w->timeouts ||
         (hsm_i2s_run.end == HSM_I2S_DEADLINE && (!ops || (c.load == HSM_I2S_MIX &&
          (!w->ops[0] || !w->ops[1] || !w->ops[2] || !w->ops[3])))));
    bool stream_fault = hsm_i2s_run.audio_error || (c.load == HSM_I2S_CPU && completed && !w->slots) ||
        hsm_i2s_run.failed || d.underruns || d.recoveries ||
        d.errors || d.timeouts || d.drain_timeouts || irq || d.lcd_timeouts || d.lcd_cancels ||
        hsm_i2s_run.lcd_errors || d.samples + 3U * AUDIO_I2S_FRAMES < expected;
    if (c.load == HSM_I2S_NONE && !c.lcd) {
        hsm_i2s_run.none = (hsm_i2s_control_t){c.seconds, 0, completed && !stream_fault};
    }
    if (c.load == HSM_I2S_CPU) {
        hsm_i2s_run.cpu[c.lcd] = (hsm_i2s_control_t){c.seconds, duty, completed && !stream_fault};
    }
    const hsm_i2s_control_t cpu = hsm_i2s_run.cpu[c.lcd];
    bool none_match = hsm_i2s_run.none.seconds == c.seconds;
    bool cpu_match = cpu.seconds == c.seconds;
    bool duty_match = c.load < HSM_I2S_CMAC || hsm_i2s_duty_matches(cpu.duty_pct, duty);
    hsm_i2s_verdict_t verdict = hsm_i2s_verdict(c.load, hsm_fault, stream_fault,
        none_match && hsm_i2s_run.none.clean, cpu_match && duty_match && cpu.clean);
    if (verdict > hsm_i2s_run.worst) { hsm_i2s_run.worst = verdict; }
    snprintf(line, sizeof(line),
        "HSMI2S CASE index=%u load=%s bytes=%" PRIu32 " seconds=%" PRIu32 " lcd=%u elapsed_ms=%" PRIu32
        " hsm_ops=%" PRIu32 " hsm_bytes=%" PRIu64 " tokens=%" PRIu32 " token_errors=%" PRIu32
        " cmac=%" PRIu32 " ctr=%" PRIu32 " sha=%" PRIu32 " rng=%" PRIu32
        " hsm_errors=%" PRIu32 " mismatches=%" PRIu32 " hsm_timeouts=%" PRIu32 " rc=%d longest_us=%" PRIu32
        " slots=%" PRIu32 " overruns=%" PRIu32 " worker_us=%" PRIu64 " worker_pct=%" PRIu32
        " samples=%" PRIu32 " expected=%" PRIu32 " underruns=%" PRIu32 " recoveries=%" PRIu32
        " errors=%" PRIu32 " failed=%" PRIu32 " PTR_ERR=%u BUS_ERR=%u WCLK=%u timeout=%u"
        " audio_timeouts=%" PRIu32 " drain_timeouts=%" PRIu32 " min_ring=%" PRIu32 " idle_pct=%" PRIu32
        " lcd_frames=%" PRIu32 " lcd_timeouts=%" PRIu32 " lcd_cancels=%" PRIu32 " lcd_errors=%" PRIu32
        " none=%s cpu=%s end=%s verdict=%s\r\n",
        hsm_i2s_run.index + 1U, hsm_i2s_load_name(c.load), c.bytes, c.seconds, (unsigned)c.lcd, hsm_i2s_run.elapsed,
        ops, w->bytes, w->tokens, w->token_errors, w->ops[0], w->ops[1], w->ops[2], w->ops[3],
        w->errors, w->mismatches, w->timeouts, w->rc, w->max_us, w->slots, w->overruns, hsm_i2s_run.worker_us, duty,
        d.samples, expected, d.underruns, d.recoveries, d.errors, hsm_i2s_run.failed,
        (unsigned)((irq & I2S_IRQFLAGS_PTRERR_M) != 0), (unsigned)((irq & I2S_IRQFLAGS_BUSERR_M) != 0),
        (unsigned)((irq & I2S_IRQFLAGS_WCLKERR_M) != 0), (unsigned)((irq & I2S_IRQFLAGS_WCLKTOUT_M) != 0),
        d.timeouts, d.drain_timeouts, hsm_i2s_run.min_fill, idle > 100 ? 100 : idle,
        hsm_i2s_run.lcd_frames, d.lcd_timeouts, d.lcd_cancels, hsm_i2s_run.lcd_errors,
        none_match ? (hsm_i2s_run.none.clean ? "clean" : "fault") : "missing",
        !cpu_match ? "missing" : !cpu.clean ? "fault" : duty_match ? "clean" : "unmatched",
        ends[hsm_i2s_run.end], hsm_i2s_verdict_name(verdict));
    cc35_console_write(line);
}

static void hsm_i2s_finish(void)
{
    char line[128];
    if (!hsm_i2s_run.quarantined) {
        lcd_buffers_release(LCD_BUFFERS_BENCH);
        lvport_asset_return(hsm_i2s_run.display_was_paused);
        if (hsm_i2s_run.policy) { Power_enablePolicy(); }
    }
    snprintf(line, sizeof(line), "HSMI2S END cases=%u stopped=%u reset_needed=%u verdict=%s\r\n",
        hsm_i2s_run.index + 1U, (unsigned)hsm_i2s_run.stop,
        (unsigned)(hsm_i2s_run.failed || hsm_i2s_run.quarantined), hsm_i2s_verdict_name(hsm_i2s_run.worst));
    if (hsm_i2s_run.failed || hsm_i2s_run.quarantined) { cc35_console_write("HSMI2S RESET needed\r\n"); }
    cc35_console_write(line);
    hsm_i2s_run.phase = HSM_I2S_IDLE;
}

void hsm_i2s_test_poll(void)
{
    if (hsm_i2s_run.phase == HSM_I2S_IDLE) { return; }
    const uint32_t now = hsm_i2s_ms();
    const uint32_t duration = hsm_i2s_run.config.seconds * 1000U;
    uint32_t completed, failed;
    audio_i2s_progress(&completed, &failed);
    bool busy;
    hsm_i2s_watch_t watch;
    hsm_i2s_work_t work = hsm_i2s_work_snapshot(&busy, &watch);
    hsm_i2s_end_t end = hsm_i2s_end(now, hsm_i2s_run.started, duration, failed != 0, hsm_i2s_run.stop, watch);
    if (end == HSM_I2S_HSM_TIMEOUT || (work.timeouts && !busy && !hsm_i2s_run.quarantined)) {
        hsm_i2s_quarantine(end == HSM_I2S_HSM_TIMEOUT);
        if (hsm_i2s_run.phase == HSM_I2S_PREP) { hsm_i2s_play(false); }
        if (hsm_i2s_run.phase == HSM_I2S_PLAY) { hsm_i2s_drain(HSM_I2S_HSM_TIMEOUT); }
        return;
    }
    switch (hsm_i2s_run.phase) {
    case HSM_I2S_PREP:
        if (!busy) { hsm_i2s_play(!hsm_i2s_run.stop); }
        break;
    case HSM_I2S_PLAY:
        if (hsm_i2s_run.audio_error || end != HSM_I2S_CONTINUE) { hsm_i2s_drain(end); }
        else if (hsm_i2s_run.config.lcd && !hsm_i2s_run.lcd_errors) {
            if (st7789_fill(0x0841)) { ++hsm_i2s_run.lcd_errors; }
            else { ++hsm_i2s_run.lcd_frames; }
        }
        break;
    case HSM_I2S_DRAIN:
        if (busy) { break; }
        hsm_i2s_report(&work);
        if (!hsm_i2s_run.stop && !hsm_i2s_run.failed && hsm_i2s_run.suite &&
            hsm_i2s_suite_case(hsm_i2s_run.index + 1U, hsm_i2s_run.config.seconds, &hsm_i2s_run.config)) {
            ++hsm_i2s_run.index;
            hsm_i2s_start_case();
        } else { hsm_i2s_finish(); }
        break;
    case HSM_I2S_IDLE:
        break;
    }
}

int hsm_i2s_test_busy(void)
{
    return hsm_i2s_run.phase != HSM_I2S_IDLE || hsm_i2s_run.quarantined;
}

void hsm_i2s_test_help(void)
{
    cc35_console_write("HSMI2S RUN NONE|CPU|CMAC|CTR|SHA|RNG|MIX 64|1024|4096 <1..600> [lcd] | SUITE <1..600> | STATUS | STOP\r\n");
}

static const char *hsm_i2s_refusal(void)
{
    if (hsm_i2s_run.quarantined) { return "reset_needed"; }
    if (hsm_i2s_run.phase != HSM_I2S_IDLE) { return "running"; }
#if CC35_WIFI
    if (wifi_radio_active() || asset_service_upload_pending()) { return "wifi"; }
#endif
#if CC35_FLASH_RADIO_TEST
    if (flash_stress_running()) { return "flash_stress"; }
#endif
    if (lvport_assets_running()) { return "assets"; }
    if (asset_player_reset_pending()) { return "reset_pending"; }
    audio_i2s_stats_t s;
    audio_i2s_stats(&s);
    if (s.failed) { return "reset_needed"; }
    if (s.running) { return "audio"; }
    return prof_hz() ? NULL : "timebase";
}

int hsm_i2s_test_command(const char *line)
{
    hsm_i2s_case_t request;
    const hsm_i2s_command_t command = hsm_i2s_parse(line, &request);
    char response[192];
    if (command == HSM_I2S_OTHER) { return 0; }
    if (command == HSM_I2S_INVALID) { hsm_i2s_test_help(); return 1; }
    if (command == HSM_I2S_STATUS) {
        bool busy;
        hsm_i2s_watch_t watch;
        hsm_i2s_work_t work = hsm_i2s_work_snapshot(&busy, &watch);
        snprintf(response, sizeof(response), "HSMI2S STATUS active=%u case=%u load=%s pending=%u tokens=%" PRIu32
            " hsm_errors=%" PRIu32 " reset_needed=%u\r\n", (unsigned)(hsm_i2s_run.phase != HSM_I2S_IDLE),
            hsm_i2s_run.index + 1U, hsm_i2s_load_name(hsm_i2s_run.config.load), (unsigned)watch.pending,
            work.tokens, work.errors, (unsigned)(hsm_i2s_run.failed || hsm_i2s_run.quarantined));
        cc35_console_write(response);
        return 1;
    }
    if (command == HSM_I2S_STOP) {
        hsm_i2s_run.stop = hsm_i2s_run.phase != HSM_I2S_IDLE;
        cc35_console_write(hsm_i2s_run.stop ? "HSMI2S STOP requested\r\n" : "HSMI2S STOP idle\r\n");
        return 1;
    }

    const char *reason = hsm_i2s_refusal();
    if (!reason && !hsm_i2s_worker.task) {
        hsm_i2s_worker.task = xTaskCreateStatic(hsm_i2s_worker_task, "hsm_i2s",
            HSM_I2S_STACK / sizeof(StackType_t), NULL, 1, hsm_i2s_worker.stack, &hsm_i2s_worker.tcb);
        if (!hsm_i2s_worker.task) { reason = "task"; }
    }
    if (!reason) {
        hsm_i2s_run.display_was_paused = lvport_asset_pause();
        if (hsm_i2s_run.display_was_paused < 0) { reason = "display"; }
        else if (lcd_buffers_claim(LCD_BUFFERS_BENCH)) {
            lvport_asset_return(hsm_i2s_run.display_was_paused);
            reason = "display_buffers";
        }
    }
    if (reason) {
        snprintf(response, sizeof(response), "HSMI2S REFUSED reason=%s\r\n", reason);
        cc35_console_write(response);
        return 1;
    }
    hsm_i2s_worker.input = (uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, 1, 0);
    hsm_i2s_worker.output = (uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, 1, 1);
    memset(hsm_i2s_worker.input, 0, 4096);
    for (uint8_t n = 0; n < sizeof(hsm_i2s_worker.key); ++n) { hsm_i2s_worker.key[n] = n; }
    hsm_i2s_run.policy = Power_disablePolicy();
    hsm_i2s_run.config = request;
    hsm_i2s_run.index = 0;
    hsm_i2s_run.suite = command == HSM_I2S_SUITE;
    hsm_i2s_run.stop = false;
    hsm_i2s_run.worst = HSM_I2S_CLEAN;
    if (hsm_i2s_run.suite) {
        hsm_i2s_run.none = (hsm_i2s_control_t){0};
        memset(hsm_i2s_run.cpu, 0, sizeof(hsm_i2s_run.cpu));
        (void)hsm_i2s_suite_case(0, request.seconds, &hsm_i2s_run.config);
    }
    cc35_console_write(hsm_i2s_run.suite ? "HSMI2S START suite=1 cases=11\r\n" : "HSMI2S START suite=0 cases=1\r\n");
    hsm_i2s_start_case();
    return 1;
}
