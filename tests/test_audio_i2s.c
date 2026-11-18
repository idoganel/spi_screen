/* Real task service and callbacks with deterministic RTOS/peripheral substitutes. */
#include <stdio.h>
#include <stdlib.h>
#define __attribute__(x)
#include "../platform/cc35xx/audio_i2s.c"
#undef __attribute__
#undef audio

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static uint32_t test_tick, test_cycles, test_pointer, test_next, test_starts, test_stops, test_fills;
static int test_isr, test_clocks;
static I2S_Params test_params;
static I2S_Config test_handle;
static I2S_Transaction *test_head;
uint32_t xTaskGetTickCount(void) { CHECK(!test_isr); return test_tick; }
uint32_t xTaskGetTickCountFromISR(void) { CHECK(test_isr); return test_tick; }
void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t *wake) { (void)task; *wake = 0; CHECK(test_isr); }
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait) { (void)clear; (void)wait; return 0; }
void xTaskNotifyGive(TaskHandle_t task) { (void)task; }
TaskHandle_t xTaskCreateStatic(void (*fn)(void *), const char *name, size_t depth,
    void *arg, unsigned priority, StackType_t *stack, StaticTask_t *tcb)
{
    (void)fn; (void)name; (void)arg; (void)stack;
    CHECK(priority == 2 && depth == 768); return tcb;
}
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *storage) { return storage; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait)
{
    (void)wait;
    for (unsigned i = 0; i < 2000 && !sem->token; ++i) { audio_i2s_service(); ++test_tick; }
    CHECK(sem->token); sem->token = 0; return 1;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem) { sem->token = 1; return 1; }
uint32_t prof_cycles(void) { CHECK(!test_isr); test_cycles += 160; return test_cycles; }
uint32_t prof_hz(void) { return 160000000U; }
void cc35_console_write(const char *text) { (void)text; }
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
    CHECK(index == 0 && !test_clocks); test_params = *p; return &test_handle;
}
void I2S_close(I2S_Handle h) { (void)h; CHECK(!test_clocks && !test_pointer && !test_next); }
void I2S_stopWrite(I2S_Handle h) { (void)h; CHECK(!test_pointer && !test_next); ++test_stops; }
void I2S_stopClocks(I2S_Handle h) { (void)h; test_clocks = 0; test_pointer = 0; }
void I2S_startWrite(I2S_Handle h) { (void)h; CHECK(test_clocks); }
void I2S_startClocks(I2S_Handle h) { (void)h; CHECK(!test_clocks); test_clocks = 1; ++test_starts; }
void I2S_setWriteQueueHead(I2S_Handle h, I2S_Transaction *tx) { (void)h; test_head = tx; }
void I2S_Transaction_init(I2S_Transaction *tx) { memset(tx, 0, sizeof(*tx)); }
void I2SDisableInt(uint32_t base, uint32_t bits) { CHECK(base == I2S_BASE && bits == I2S_INT_ALL); }
uint32_t I2SGetOutPointerNext(uint32_t base) { (void)base; return test_next; }
uint32_t I2SGetOutPointer(uint32_t base) { (void)base; return test_pointer; }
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
    CHECK(!audio_i2s_start(44100, 441000, test_source, &test_fills));
    CHECK(test_fills == 4 && test_starts == 1);
    CHECK(test_params.SD0Use == I2S_SD0_DISABLED && test_params.SD1Use == I2S_SD1_OUTPUT);
    CHECK(test_params.afterWordPadding == 16 && test_params.fixedBufferLength == 1024 && !test_params.CCLKDivider);
    /* WFF3 reports tx 0 before ownership is safe: it must not be refilled. */
    test_isr = 1; test_params.writeCallback(&test_handle, I2S_TRANSACTION_SUCCESS, test_head); test_isr = 0;
    audio_i2s_service(); CHECK(test_fills == 4);
    test_tick += 6;
    I2S_Transaction *next = (I2S_Transaction *)test_head->queueElement.next;
    test_isr = 1; test_params.writeCallback(&test_handle, I2S_TRANSACTION_SUCCESS, next); test_isr = 0;
    CHECK(audio_i2s_state.completed == 256 && audio_i2s_state.queued == 3);
    audio_i2s_service(); CHECK(test_fills == 5);
    CHECK(audio_i2s_state.tx[0].arg == 1024 && audio_i2s_pcm[0][0] == 1024);
    CHECK(audio_i2s_position() >= 256 && audio_i2s_position() <= 512);
    /* Stuck hardware must hit the bounded drain, never SDK's unbounded spin. */
    test_pointer = test_next = 1; test_fault(); audio_i2s_service();
    CHECK(audio_i2s_state.recovering == 1 && !audio_i2s_state.stats.running);
    uint32_t fills = test_fills, restart = test_starts;
    test_tick += 49; audio_i2s_service(); CHECK(test_fills == fills && test_clocks);
    ++test_tick; audio_i2s_service(); CHECK(!test_clocks && !test_next && !test_stops);
    test_tick += 49; audio_i2s_service(); CHECK(test_starts == restart);
    ++test_tick; audio_i2s_service(); CHECK(test_starts == restart + 1 && test_fills == fills + 4);
    CHECK(audio_i2s_state.stats.recoveries == 1 && audio_i2s_state.backoff == 100);
    CHECK(audio_i2s_state.tx[0].arg == 256); /* Replay unconfirmed queued samples. */
    test_fault(); audio_i2s_service();
    test_tick += 99; audio_i2s_service(); CHECK(test_starts == restart + 1);
    ++test_tick; audio_i2s_service(); CHECK(test_starts == restart + 2 && audio_i2s_state.backoff == 200);
    const uint32_t backoffs[] = {200, 400, 800, 1000, 1000};
    for (unsigned i = 0; i < sizeof(backoffs) / sizeof(backoffs[0]); ++i) {
        CHECK(audio_i2s_state.backoff == backoffs[i]);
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
    CHECK(!audio_i2s_start(22050, 22050, test_source, &test_fills));
    test_tick += 101; audio_i2s_service(); CHECK(audio_i2s_state.stats.underruns == 1);
    audio_i2s_stop();
    test_tick = UINT32_MAX - 10U;
    CHECK(!audio_i2s_start(22050, 22050, test_source, &test_fills));
    test_fault(); audio_i2s_service(); restart = test_starts;
    test_tick += 49; audio_i2s_service(); CHECK(test_starts == restart);
    ++test_tick; audio_i2s_service(); CHECK(test_starts == restart + 1U);
    audio_i2s_stop();
    puts("I2S queue ownership, clocks, priority, watchdog, WS recovery/backoff, stuck drain, cancellation PASS");
    return 0;
}
