/* Run the production owner once with fake XMEM/RTOS and health producers. */
#include <stdint.h>
static uint32_t test_time;
#define FLASH_STRESS_TIME_US() test_time
#define __attribute__(x)
#include "../platform/cc35xx/flash_stress.c"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static uint8_t test_flash[ASSET_STORE_REGION_BYTES];
static int test_layout = 1, test_pending, test_open_fail;
static unsigned test_opens, test_closes, test_erases, test_writes, test_notifies, test_delays;
static audio_i2s_health_t test_audio;
static char test_output[16000];
void cc35_console_write(const char *s) { CHECK(strlen(test_output) + strlen(s) < sizeof(test_output)); strcat(test_output, s); }
uint32_t cc35_console_overruns(void) { return 3; }
int asset_player_reset_pending(void) { return test_pending; }
int asset_flash_store_layout(uint32_t *physical, uint32_t *logical)
{
    if (!test_layout) { return 0; }
    *physical = 0x1b3000; *logical = 0xa01b3000;
    return 1;
}
void wifi_health(uint32_t *up, uint32_t *disconnects) { *up = 1; *disconnects = 0; }
void wifi_hif_snapshot(wifi_hif_stats_t *h) { memset(h, 0, sizeof(*h)); }
void audio_i2s_health(audio_i2s_health_t *health) { *health = test_audio; }
void sys_stats_health(sys_stats_health_t *s) { memset(s, 0, sizeof(*s)); }
TaskHandle_t xTaskCreateStatic(void (*entry)(void *), const char *name, unsigned words,
    void *arg, unsigned priority, StackType_t *stack, StaticTask_t *tcb)
{
    CHECK(entry && !strcmp(name, "flash_stress") && words * sizeof(StackType_t) == 4096 && !arg && priority == 0);
    CHECK(stack == flash_stress_stack && tcb == &flash_stress_tcb); return (void *)1;
}
void xTaskNotifyGive(TaskHandle_t task) { CHECK(task); ++test_notifies; }
unsigned ulTaskNotifyTake(int clear, uint32_t ticks) { (void)clear; (void)ticks; return 1; }
void vTaskDelay(uint32_t ticks) { ++test_delays; test_time += ticks * 1000; }
void vTaskSuspendAll(void) { }
int xTaskResumeAll(void) { return 1; }
/* The report must hold the lock around its write and never nest it. */
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { CHECK(b); b->taken = 0; return b; }
int xSemaphoreTake(SemaphoreHandle_t l, uint32_t t) { (void)t; CHECK(l && !l->taken); l->taken = 1; return 1; }
int xSemaphoreGive(SemaphoreHandle_t l) { CHECK(l && l->taken); l->taken = 0; return 1; }
void XMEMWFF3_init(void) { }
XMEM_Handle XMEMWFF3_open(XMEM_Params *p)
{
    CHECK(test_layout && p->regionBase == 0x1b3000 && p->regionStartAddr == 0xa01b3000 && p->regionSize == sizeof(test_flash));
    ++test_opens; return test_open_fail ? NULL : (void *)1;
}
int XMEMWFF3_close(XMEM_Handle h) { CHECK(h); ++test_closes; return 0; }
int XMEMWFF3_read(XMEM_Handle h, size_t offset, void *data, size_t size, unsigned flags)
{ CHECK(h && !flags && offset + size <= sizeof(test_flash)); memcpy(data, test_flash + offset, size); test_time += 20; return 0; }
int XMEMWFF3_write(XMEM_Handle h, size_t offset, void *data, size_t size, unsigned flags)
{ CHECK(h && !flags && offset + size <= sizeof(test_flash)); ++test_writes; memcpy(test_flash + offset, data, size); test_time += 1000; return 0; }
int XMEMWFF3_erase(XMEM_Handle h, size_t offset, size_t size)
{
    CHECK(h && offset + size <= sizeof(test_flash));
    if (++test_erases == 2 && test_audio.streaming) {
        /* Recovery finished before XMEM returned. Endpoint DMA alone misses this gap. */
        ++test_audio.underruns;
        test_audio.silent_us += 25000;
    }
    memset(test_flash + offset, 255, size);
    test_time += 25000;
    return 0;
}
int main(void)
{
    CHECK(!flash_stress_command("LCD TEST"));
    CHECK(flash_stress_command("FLASH STRESS 0") && !test_notifies);
    CHECK(flash_stress_command("FLASH STRESS 1 321") && !test_notifies);
    CHECK(flash_stress_command("FLASH STRESS 1 2 0 512") && !test_notifies);
    CHECK(flash_stress_command("FLASH STRESS READ 1 2 4") && !test_notifies);
    CHECK(flash_stress_command("FLASH STRESS 1 2 0 4096 extra") && !test_notifies);
    test_pending = 1; CHECK(flash_stress_command("FLASH STRESS 1") && !test_notifies); test_pending = 0;
    memset(test_flash, 0xaa, sizeof(test_flash));
    CHECK(flash_stress_command("FLASH STRESS 1 2 20 4096") && test_notifies == 1 && flash_stress_running());
    CHECK(flash_stress_command("FLASH STRESS 1") && test_notifies == 1);
    test_audio = (audio_i2s_health_t){.streaming = 1, .session = 1, .min_ring = 3,
        .underruns = 4, .silent_us = 500000};
    flash_stress_run();
    CHECK(!flash_stress_running() && flash_stress_invalidated() && test_erases == 2 && test_delays == 1);
    CHECK(strstr(test_output, "store=invalidated") && strstr(test_output, "FLASH STRESS DONE mode=rw") && strstr(test_output, "verify_errors=0"));
    CHECK(strstr(test_output, "erase_p50_us=25000 erase_p99_us=25000") && strstr(test_output, "min_ring=3"));
    CHECK(strstr(test_output, "audio_underruns=1") &&
          strstr(test_output, "audio_silent_ms=25 audio_erase_no_gap=1"));
    CHECK(test_opens == test_closes && !flash_stress_handle);
    unsigned writes = test_writes;
    CHECK(flash_stress_command("FLASH STRESS READ 1 2")); flash_stress_run();
    CHECK(test_writes == writes && test_erases == 2);
    CHECK(!flash_stress_after.erase_no_gap);
    CHECK(flash_stress_command("FLASH STRESS 1 2"));
    CHECK(flash_stress_command("FLASH STRESS STOP")); flash_stress_run();
    CHECK(flash_stress_core.stopped && test_erases == 2);
    CHECK(flash_stress_command("FLASH STRESS STATUS"));
    CHECK(strstr(test_output, "erase_hist6=") && strstr(test_output, "wifi_up_before=1 wifi_up_after=1") && strstr(test_output, "uart_overruns=0"));
    flash_stress_handle = (void *)1;
    CHECK(flash_stress_read(NULL, ASSET_STORE_REGION_BYTES, flash_stress_buffer, 1));
    CHECK(flash_stress_write(NULL, UINT32_MAX, flash_stress_buffer, 4));
    CHECK(flash_stress_erase(NULL, ASSET_STORE_REGION_BYTES, 4096));
    CHECK(flash_stress_erase(NULL, 1, 4096)); flash_stress_handle = NULL;
    test_layout = 0; unsigned opens = test_opens;
    CHECK(flash_stress_command("FLASH STRESS 1 2")); flash_stress_run(); CHECK(test_opens == opens && test_erases == 2);
    test_layout = 1; test_open_fail = 1;
    CHECK(flash_stress_command("FLASH STRESS 1 2")); flash_stress_run(); CHECK(!flash_stress_running() && test_erases == 2);
    puts("production stress adapter PASS: commands, task, layout, bounded XMEM, invalidation, reporting, handoff/busy, READ, STOP");
    return 0;
}
