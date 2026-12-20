/* Real task service and callbacks with deterministic RTOS/peripheral substitutes. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
static uint32_t test_tick;
#if CC35_FLASH_RADIO_TEST
#define AUDIO_I2S_TIME_US() (test_tick * 1000U)
#endif
#define __attribute__(x)
#include "../platform/cc35xx/audio_i2s.c"
#undef __attribute__
#undef audio

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static uint32_t test_cycles, test_pointer, test_next, test_starts, test_stops, test_fills;
#if CC35_ERASE_AUDIO
static uint32_t test_notifies;
#endif
static int test_isr, test_clocks;
static uint32_t test_suppress_request, test_opens, test_closes, test_in, test_in_next;
static int test_lose_start_ack, test_errors;
static I2S_Params test_params;
static I2S_Config test_handle;
static I2S_Transaction *test_head;
uint32_t test_registers[3];
uint32_t I2SIntStatus(uint32_t base, bool masked) { (void)base; CHECK(!masked); return 0; }
int_fast16_t Power_getConstraintCount(uint_fast16_t id) { CHECK(id == PowerWFF3_DISALLOW_SLEEP); return (int_fast16_t)test_clocks; }
int_fast16_t Power_getDependencyCount(uint_fast16_t id) { CHECK(id == PowerWFF3_PERIPH_I2S); return 1; }
uint32_t xTaskGetTickCount(void) { CHECK(!test_isr); return test_tick; }
uint32_t xTaskGetTickCountFromISR(void) { CHECK(test_isr); return test_tick; }
void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t *wake) { (void)task; *wake = 0; CHECK(test_isr); }
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait) { (void)clear; (void)wait; return 0; }
void xTaskNotifyGive(TaskHandle_t task)
{
    (void)task;
    CHECK(audio_i2s_wait_ticks() == 1);
#if CC35_ERASE_AUDIO
    ++test_notifies;
#endif
}
TaskHandle_t xTaskCreateStatic(void (*fn)(void *), const char *name, size_t depth,
    void *arg, unsigned priority, StackType_t *stack, StaticTask_t *tcb)
{
    (void)fn; (void)name; (void)arg; (void)stack;
    CHECK(priority == 2 && depth == 768); return tcb;
}
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *storage) { return storage; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait)
{
    CHECK(wait <= 250);
    for (uint32_t i = 0; i < wait && !sem->token; ++i) {
        int start = audio_i2s_state.request == 1;
        if (!test_suppress_request || audio_i2s_state.request != test_suppress_request) { audio_i2s_service(); }
        if (start && test_lose_start_ack) { sem->token = 0; }
        ++test_tick;
    }
    if (!sem->token) { return 0; }
    sem->token = 0; return 1;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem) { sem->token = 1; return 1; }
uint32_t prof_cycles(void) { CHECK(!test_isr); test_cycles += 160; return test_cycles; }
uint32_t prof_hz(void) { return 160000000U; }
void cc35_console_write(const char *text) { if (strstr(text, "AUDIO ERROR")) { ++test_errors; } }
void List_clearList(List_List *l) { l->head = l->tail = NULL; }
List_Elem *List_get(List_List *l) { List_Elem *e = l->head; if (e) List_remove(l, e); return e; }
List_Elem *List_prev(List_Elem *e) { return e->prev; }
void List_remove(List_List *l, List_Elem *e)
{
    if (e->prev) e->prev->next = e->next; else l->head = e->next;
    if (e->next) e->next->prev = e->prev; else l->tail = e->prev;
    e->prev = e->next = NULL;
}
void List_put(List_List *l, List_Elem *e)
{
    e->next = NULL; e->prev = l->tail;
    if (l->tail) l->tail->next = e; else l->head = e;
    l->tail = e;
}
void I2S_init(void) {}
void I2S_Params_init(I2S_Params *p) { memset(p, 0, sizeof(*p)); }
I2S_Handle I2S_open(unsigned index, I2S_Params *p)
{
    CHECK(index == 0 && !test_clocks); ++test_opens; test_params = *p; return &test_handle;
}
void I2S_close(I2S_Handle h) { (void)h; CHECK(!test_clocks && !test_pointer && !test_next && !test_in && !test_in_next); ++test_closes; }
void I2S_stopWrite(I2S_Handle h) { (void)h; CHECK(!test_pointer && !test_next); ++test_stops; }
/* AIFDMACFG=0 is a DMA barrier, not a write to read-only AIFOUTPTR. */
void I2S_stopClocks(I2S_Handle h) { (void)h; CHECK(test_clocks); test_clocks = 0; }
void I2S_startWrite(I2S_Handle h) { (void)h; CHECK(test_clocks); }
void I2S_startClocks(I2S_Handle h) { (void)h; CHECK(!test_clocks); test_clocks = 1; ++test_starts; }
void I2S_setWriteQueueHead(I2S_Handle h, I2S_Transaction *tx) { (void)h; test_head = tx; }
void I2S_Transaction_init(I2S_Transaction *tx) { memset(tx, 0, sizeof(*tx)); }
void I2SDisableInt(uint32_t base, uint32_t bits) { CHECK(base == I2S_BASE && bits == I2S_INT_ALL); }
uint32_t I2SGetOutPointerNext(uint32_t base) { (void)base; return test_next; }
uint32_t I2SGetOutPointer(uint32_t base) { (void)base; return test_pointer; }
uint32_t I2SGetInPointerNext(uint32_t base) { (void)base; return test_in_next; }
uint32_t I2SGetInPointer(uint32_t base) { (void)base; return test_in; }
void I2SSetOutPointer(uint32_t base, uint32_t pointer) { (void)base; CHECK(!test_clocks); test_next = pointer; }
static void test_source(void *context, uint32_t position, int16_t *out, uint32_t frames)
{
    CHECK(context == &test_fills && !test_isr);
    ++test_fills;
    for (uint32_t i = 0; i < frames; ++i) { out[i * 2U] = out[i * 2U + 1U] = (int16_t)(position + i); }
}
static void test_fault(void)
{
    test_isr = 1; test_params.errorCallback(&test_handle, I2S_WS_ERROR, NULL); test_isr = 0;
}
int main(void)
{
#if CC35_ERASE_AUDIO
    audio_i2s_sector_restored();
    CHECK(test_notifies == 0);
#endif
    CHECK(!audio_i2s_start(44100, 441000, test_source, &test_fills));
#if CC35_ERASE_AUDIO
    uint32_t before = test_notifies;
    audio_i2s_sector_restored();
    CHECK(test_notifies == before + 1);
#endif
    CHECK(test_fills == 4 && test_starts == 1);
    CHECK(audio_i2s_wait_ticks() == 1);
    CHECK(test_params.SD0Use == I2S_SD0_DISABLED && test_params.SD1Use == I2S_SD1_OUTPUT);
    CHECK(test_params.afterWordPadding == 16 && test_params.fixedBufferLength == AUDIO_I2S_FRAMES * 4U && !test_params.CCLKDivider);
    /* WFF3 reports tx 0 before ownership is safe: it must not be refilled. */
    test_isr = 1; test_params.writeCallback(&test_handle, I2S_TRANSACTION_SUCCESS, test_head); test_isr = 0;
    audio_i2s_service(); CHECK(test_fills == 4);
    test_tick += 6;
    I2S_Transaction *next = (I2S_Transaction *)test_head->queueElement.next;
    test_isr = 1; test_params.writeCallback(&test_handle, I2S_TRANSACTION_SUCCESS, next); test_isr = 0;
    CHECK(audio_i2s_state.completed == AUDIO_I2S_FRAMES && audio_i2s_state.queued == 3);
    audio_i2s_service(); CHECK(test_fills == 5);
    CHECK(audio_i2s_state.tx[0].arg == AUDIO_I2S_RING * AUDIO_I2S_FRAMES &&
          audio_i2s_pcm[0][0] == (int16_t)(AUDIO_I2S_RING * AUDIO_I2S_FRAMES));
    CHECK(audio_i2s_position() >= AUDIO_I2S_FRAMES && audio_i2s_position() <= 2U * AUDIO_I2S_FRAMES);
    /* Stuck hardware must hit the bounded drain, never SDK's unbounded spin. */
    test_pointer = test_next = 1; test_fault(); audio_i2s_service();
    CHECK(audio_i2s_state.recovering == 1 && !audio_i2s_state.stats.running);
    CHECK(audio_i2s_wait_ticks() == 1);
    uint32_t fills = test_fills, restart = test_starts;
    test_tick += 49; audio_i2s_service(); CHECK(test_fills == fills && test_clocks);
    ++test_tick; audio_i2s_service(); CHECK(!test_clocks && !test_next && !test_stops);
    CHECK(test_pointer == 1); /* The old fake incorrectly erased the board bug. */
    CHECK(audio_i2s_wait_ticks() == 1);
    test_tick += 49; audio_i2s_service(); CHECK(test_starts == restart);
    ++test_tick; audio_i2s_service(); CHECK(test_starts == restart + 1 && test_fills == fills + 4);
    CHECK(audio_i2s_state.stats.recoveries == 1 && audio_i2s_state.backoff == 100);
    CHECK(audio_i2s_state.tx[0].arg == AUDIO_I2S_FRAMES); /* Replay unconfirmed queued samples. */
    test_pointer = 0; /* Model normal consumption after AIF reinitialization. */
    test_fault(); audio_i2s_service();
    test_tick += 99; audio_i2s_service(); CHECK(test_starts == restart + 1);
    ++test_tick; audio_i2s_service(); CHECK(test_starts == restart + 2 && audio_i2s_state.backoff == 200);
    const uint32_t backoffs[] = {200, 400, 800, 1000, 1000};
    for (unsigned i = 0; i < sizeof(backoffs) / sizeof(backoffs[0]); ++i) {
        CHECK(audio_i2s_state.backoff == backoffs[i]);
        /* Completed output breaks a consecutive failure streak, even if a
         * later fault arrives before the healthy backoff-reset interval. */
        next = (I2S_Transaction *)test_head->queueElement.next;
        audio_i2s_state.stats.failed_recoveries = 2;
        test_isr = 1; test_params.writeCallback(&test_handle, I2S_TRANSACTION_SUCCESS, next); test_isr = 0;
        CHECK(!audio_i2s_state.stats.failed_recoveries);
        test_fault(); audio_i2s_service();
        restart = test_starts;
        test_tick += backoffs[i] - 1U; audio_i2s_service(); CHECK(test_starts == restart);
        ++test_tick; audio_i2s_service(); CHECK(test_starts == restart + 1U);
    }
    test_tick += 2000;
    audio_i2s_state.progress_ms = test_tick; /* Model continuing healthy completions. */
    audio_i2s_service(); CHECK(audio_i2s_state.backoff == 50);
    test_fault(); audio_i2s_service(); audio_i2s_stop();
    fills = test_fills; restart = test_starts;
    test_tick += 5000; audio_i2s_service(); CHECK(test_starts == restart && test_fills == fills);
    CHECK(!audio_i2s_state.source && !audio_i2s_state.context && !test_clocks);
    CHECK(audio_i2s_wait_ticks() == portMAX_DELAY);
    CHECK(!audio_i2s_start(22050, 22050, test_source, &test_fills));
    test_tick += 101; audio_i2s_service(); CHECK(audio_i2s_state.stats.underruns == 1);
    audio_i2s_stop();
    test_tick = UINT32_MAX - 10U;
    CHECK(!audio_i2s_start(22050, 22050, test_source, &test_fills));
    test_fault(); audio_i2s_service(); restart = test_starts;
    test_tick += 49; audio_i2s_service(); CHECK(test_starts == restart);
    ++test_tick; audio_i2s_service(); CHECK(test_starts == restart + 1U);
    audio_i2s_stop();
    /* Clean rate changes still close only with all pointers known idle. */
    CHECK(!audio_i2s_start(22050, 22050, test_source, &test_fills));
    CHECK(!audio_i2s_stop());
    unsigned opens = test_opens, closes = test_closes;
    CHECK(!audio_i2s_start(44100, 44100, test_source, &test_fills));
    CHECK(test_closes == closes + 1 && test_opens == opens + 1);

    /* Natural end uses confirmed output (including a partial final block). */
    audio_i2s_state.completed = 44288;
    audio_i2s_service();
    CHECK(!audio_i2s_state.wanted && !audio_i2s_state.stats.running && !test_clocks);
    CHECK(audio_i2s_position() == 44100);
    CHECK(audio_i2s_wait_ticks() == portMAX_DELAY);
    CHECK(audio_i2s_command("AUDIO TONE 1000 1"));
    CHECK(audio_i2s_state.total == 22 && test_clocks);
    test_pointer = test_next = 1;
    audio_i2s_state.completed = AUDIO_I2S_FRAMES;
    audio_i2s_service(); CHECK(!audio_i2s_state.stats.running && test_clocks);
    CHECK(audio_i2s_wait_ticks() == 1);
    test_tick += 50; audio_i2s_service(); CHECK(!test_clocks && !test_next);
    CHECK(audio_i2s_wait_ticks() == portMAX_DELAY);
    CHECK(audio_i2s_position() == 22);
    test_pointer = 0;

    /* Missing start worker / missing stop worker / lost ack after priming:
     * cancel borrowed callbacks and stale requests before returning an error. */
    for (unsigned mode = 0; mode < 3; ++mode) {
        CHECK(!audio_i2s_start(22050, 22050, test_source, &test_fills));
        uint32_t timeouts = audio_i2s_state.stats.timeouts;
        int errors = test_errors;
        test_suppress_request = mode == 0 ? 1U : mode == 1 ? 2U : 0U;
        test_lose_start_ack = mode == 2;
        uint32_t begin = test_tick;
        int result = mode == 1 ? audio_i2s_stop() : audio_i2s_start(22050, 22050, test_source, &test_fills);
        CHECK(result == -1 && test_tick - begin >= 250 && test_tick - begin <= 251);
        CHECK(audio_i2s_state.stats.timeouts == timeouts + 1 && test_errors == errors + 1);
        CHECK(!audio_i2s_state.source && !audio_i2s_state.context && !test_clocks);
        CHECK(!audio_i2s_state.request && !audio_i2s_state.wanted);
        fills = test_fills; restart = test_starts;
        test_suppress_request = 0; test_lose_start_ack = 0;
        audio_i2s_service(); CHECK(test_fills == fills && test_starts == restart);
        /* A stale token must not acknowledge the next request. */
        xSemaphoreGive(audio_i2s_state.ack);
        test_suppress_request = 2;
        CHECK(audio_i2s_stop() == -1);
        test_suppress_request = 0;
        CHECK(!audio_i2s_start(22050, 22050, test_source, &test_fills));
        CHECK(!audio_i2s_stop());
    }
    CHECK(audio_i2s_command("AUDIO TONE 1000 20000"));
    CHECK(audio_i2s_command("AUDIO STOP") && !test_clocks);
    CHECK(!audio_i2s_start(22050, 220500, test_source, &test_fills));
    /* A duplicated/stale completion cannot refresh the driver's watchdog or
     * forgive failed retries; the confirmed count must strictly advance. */
    audio_i2s_state.completed = AUDIO_I2S_FRAMES;
    audio_i2s_state.stats.failed_recoveries = 2;
    uint32_t progress = audio_i2s_state.progress_ms;
    test_tick += 5;
    next = (I2S_Transaction *)test_head->queueElement.next;
    test_isr = 1; test_params.writeCallback(&test_handle, I2S_TRANSACTION_SUCCESS, next); test_isr = 0;
    CHECK(audio_i2s_state.completed == AUDIO_I2S_FRAMES && audio_i2s_state.stats.failed_recoveries == 2);
    CHECK(audio_i2s_state.progress_ms == progress);
    CHECK(!audio_i2s_stop());
#if CC35_FLASH_RADIO_TEST
    /* Stress tones keep retrying beyond the usual failure latch. Deliberate
     * STOP ends a measured recovery interval even if DMA has not restarted. */
    CHECK(audio_i2s_command("AUDIO TONE 1000 60000"));
    audio_i2s_health_t start, health;
    audio_i2s_health(&start);
    test_fault(); audio_i2s_service();
    uint32_t silent_ms = 0;
    for (unsigned attempt = 1; attempt <= AUDIO_I2S_FAILED_RECOVERIES + 2; ++attempt) {
        silent_ms += audio_i2s_state.backoff;
        test_tick += audio_i2s_state.backoff;
        audio_i2s_service();
        CHECK(test_clocks && audio_i2s_state.stats.recoveries == attempt);
        audio_i2s_health(&health);
        CHECK(health.silent_us - start.silent_us == (uint64_t)silent_ms * 1000U);
        test_fault(); audio_i2s_service();
        CHECK(!audio_i2s_state.stats.failed && audio_i2s_state.wanted);
    }
    test_tick += 17;
    audio_i2s_health(&health);
    CHECK(!health.streaming && health.underruns - start.underruns == AUDIO_I2S_FAILED_RECOVERIES + 3U);
    CHECK(health.silent_us - start.silent_us == (uint64_t)(silent_ms + 17U) * 1000U);
    CHECK(!audio_i2s_stop());
    test_tick += 10000;
    audio_i2s_health(&health);
    CHECK(health.silent_us - start.silent_us == (uint64_t)(silent_ms + 17U) * 1000U);
#endif
    /* Freeze completed while every restart can change interpolated position.
     * Three failed recovery attempts must latch failure and stop all retries. */
    CHECK(!audio_i2s_start(22050, 220500, test_source, &test_fills));
    test_pointer = test_next = 1;
    test_fault(); audio_i2s_service();
    for (unsigned attempt = 1; attempt <= AUDIO_I2S_FAILED_RECOVERIES; ++attempt) {
        test_tick += 50; audio_i2s_service();
        CHECK(!test_clocks && test_pointer == 1);
        test_tick += audio_i2s_state.backoff; audio_i2s_service();
        CHECK(test_clocks && audio_i2s_state.stats.recoveries == attempt);
        ++test_tick;
        CHECK(audio_i2s_position() > 0);
        uint32_t completed, failed;
        audio_i2s_progress(&completed, &failed); CHECK(!completed && !failed);
        test_tick += 101; audio_i2s_service();
        CHECK(audio_i2s_position() == 0);
        CHECK(audio_i2s_state.stats.failed_recoveries == attempt);
    }
    CHECK(audio_i2s_state.stats.failed && !audio_i2s_state.wanted);
    restart = test_starts; fills = test_fills;
    test_tick += 10000; audio_i2s_service();
    CHECK(!test_clocks && test_starts == restart && test_fills == fills);
    audio_i2s_stats_t stats; audio_i2s_stats(&stats);
    CHECK(stats.failed && stats.failed_recoveries == 3 && !stats.completed);
    CHECK(stats.out_current == 1 && !stats.out_next && !stats.sleep_owned && !stats.sleep_constraints);
    CHECK(!audio_i2s_stop() && !audio_i2s_state.source);
    opens = test_opens; closes = test_closes;
    CHECK(audio_i2s_start(22050, 22050, test_source, &test_fills) == -1);
    CHECK(audio_i2s_start(44100, 44100, test_source, &test_fills) == -1);
    CHECK(test_opens == opens && test_closes == closes && !test_clocks);
    CHECK(audio_i2s_command("AUDIO STATUS") && audio_i2s_command("AUDIO RESET"));
    /* Independent boot scenarios: each busy IN/OUT register rejects close. */
    test_pointer = 0;
    for (unsigned i = 0; i < 4; ++i) {
        audio_i2s_state.stats.failed = 0; /* Emulate cleared boot-time latch. */
        uint32_t *pointer = i == 0 ? &test_pointer : i == 1 ? &test_next : i == 2 ? &test_in : &test_in_next;
        *pointer = 1;
        CHECK(audio_i2s_start(44100, 44100, test_source, &test_fills) == -1);
        CHECK(audio_i2s_state.stats.failed && test_closes == closes && !test_clocks);
        *pointer = 0;
    }
    puts("I2S ownership, bounded recovery failure latch, completion reset, diagnostics, guarded close, finite tone, ack cancellation PASS");
    return 0;
}
