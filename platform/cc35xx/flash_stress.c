#include "flash_stress.h"
#include "flash_stress_core.h"
#include "asset_flash_store.h"
#include "asset_player.h"
#include "bringup.h"
#include "wifi.h"
#include "wifi_hif.h"
#include "audio_i2s.h"
#if CC35_ERASE_AUDIO == 2
#include "audio_erase.h"
#endif
#include "sys_stats.h"
#include <FreeRTOS.h>
#include <task.h>
#include <semphr.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifndef FLASH_STRESS_TIME_US
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_rtc.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#define FLASH_STRESS_TIME_US() HWREG(RTC_BASE + RTC_O_TIME1U)
#endif

#define FLASH_STRESS_RAM __attribute__((section(".internalRAM.bss.flash_stress"), aligned(8)))
#define FLASH_STRESS_DTCM __attribute__((section(".bss.flash_stress"), aligned(8)))
_Static_assert(FLASH_STRESS_SECTORS * FLASH_STRESS_SECTOR == ASSET_STORE_REGION_BYTES,
    "stress core must cover exactly the P2 vendor region");
typedef struct {
    uint32_t wifi_up, disconnects, uart;
    wifi_hif_stats_t hif;
    audio_i2s_health_t audio;
    uint32_t erase_no_gap;
#if CC35_ERASE_AUDIO == 2
    audio_erase_status_t erase_irq;
#endif
    sys_stats_health_t sys;
} flash_stress_health_t;
/* These CPU-only allocations leave DMEM for the OTA and I2S DMA reserves. */
static StackType_t flash_stress_stack[4096 / sizeof(StackType_t)] FLASH_STRESS_DTCM;
static StaticTask_t flash_stress_tcb FLASH_STRESS_RAM;
static uint8_t flash_stress_buffer[FLASH_STRESS_SECTOR] FLASH_STRESS_RAM;
static flash_stress_core_t flash_stress_core FLASH_STRESS_DTCM, flash_stress_published FLASH_STRESS_DTCM;
static flash_stress_health_t flash_stress_before FLASH_STRESS_RAM, flash_stress_after FLASH_STRESS_RAM;
static char flash_stress_text[2304] FLASH_STRESS_DTCM;
static TaskHandle_t flash_stress_task_handle;
static SemaphoreHandle_t flash_stress_report_lock;
static StaticSemaphore_t flash_stress_report_lock_buffer;
static flash_stress_config_t flash_stress_config;
static XMEM_Handle flash_stress_handle;
static uint32_t flash_stress_erase_no_gap;
static _Atomic int flash_stress_active, flash_stress_stop, flash_stress_store_invalid;

int flash_stress_running(void) { return atomic_load(&flash_stress_active); }
int flash_stress_invalidated(void) { return atomic_load(&flash_stress_store_invalid); }
static uint32_t flash_stress_us(void *context)
{
    (void)context;
    return FLASH_STRESS_TIME_US();
}
static int flash_stress_bounds(uint32_t offset, size_t size)
{
    return flash_stress_handle && offset <= ASSET_STORE_REGION_BYTES && size <= ASSET_STORE_REGION_BYTES - offset;
}
static int flash_stress_read(void *context, uint32_t offset, void *data, size_t size)
{
    (void)context;
    return !flash_stress_bounds(offset, size) ||
        XMEMWFF3_read(flash_stress_handle, offset, data, size, 0) != XMEM_STATUS_SUCCESS;
}
static int flash_stress_erase(void *context, uint32_t offset, size_t size)
{
    (void)context;
    if (!flash_stress_bounds(offset, size) || offset % ASSET_STORE_SECTOR || size != ASSET_STORE_SECTOR) {
        return 1;
    }
    audio_i2s_health_t before, after;
    audio_i2s_health(&before);
    if (XMEMWFF3_erase(flash_stress_handle, offset, size) != XMEM_STATUS_SUCCESS) { return 1; }
    audio_i2s_health(&after);
    /* Count only erases bracketed by live DMA from the same playback session.
     * Lifetime counters also catch faults that recovered before the call returned. */
    if (before.streaming && after.streaming && before.session == after.session &&
        before.underruns == after.underruns && before.silent_us == after.silent_us) {
        ++flash_stress_erase_no_gap;
    }
    return 0;
}
static int flash_stress_write(void *context, uint32_t offset, const void *data, size_t size)
{
    (void)context;
    return !flash_stress_bounds(offset, size) ||
        XMEMWFF3_write(flash_stress_handle, offset, (void *)data, size, 0) != XMEM_STATUS_SUCCESS;
}
static const flash_stress_io_t flash_stress_io = {
    NULL, flash_stress_read, flash_stress_erase, flash_stress_write, flash_stress_us
};
static void flash_stress_health(flash_stress_health_t *h)
{
    wifi_health(&h->wifi_up, &h->disconnects); wifi_hif_snapshot(&h->hif);
    audio_i2s_health(&h->audio);
    h->erase_no_gap = flash_stress_erase_no_gap;
#if CC35_ERASE_AUDIO == 2
    audio_erase_status(&h->erase_irq);
#endif
    sys_stats_health(&h->sys); h->uart = cc35_console_overruns();
}
static void flash_stress_publish(void)
{
    flash_stress_health_t health;
    flash_stress_health(&health);
    taskENTER_CRITICAL();
    flash_stress_after = health; flash_stress_published = flash_stress_core;
    taskEXIT_CRITICAL();
}
static void flash_stress_report(const char *label)
{
    /* Formatting reads the published snapshot with the scheduler suspended,
     * never IO under an IRQ mask; 2 bytes stay free for the line ending. */
    (void)xSemaphoreTake(flash_stress_report_lock, portMAX_DELAY);
    vTaskSuspendAll();
    int n = flash_stress_format(flash_stress_text, sizeof(flash_stress_text) - 2, label, &flash_stress_published);
    const flash_stress_health_t *a = &flash_stress_before, *b = &flash_stress_after;
    if (n) {
        int added = snprintf(flash_stress_text + n, sizeof(flash_stress_text) - 2 - (size_t)n,
            " wifi_up_before=%lu wifi_up_after=%lu wifi_disconnects=%lu hif_errors=%lu xmem_hif_errors=%lu "
            "secure_calls=%lu ns_overlap=%lu hif_reads=%lu hif_writes=%lu xmem_reads=%lu xmem_writes=%lu "
            "audio_underruns=%lu audio_recoveries=%lu audio_errors=%lu min_ring=%lu "
            "audio_silent_ms=%llu audio_erase_no_gap=%lu lcd_spi_errors=%lu lcd_frames=%lu "
            "lv_max_gap_before_ms=%lu lv_max_gap_ms=%lu lv_missed=%lu uart_overruns=%lu",
            (unsigned long)a->wifi_up, (unsigned long)b->wifi_up, (unsigned long)(b->disconnects - a->disconnects),
            (unsigned long)(b->hif.hif_errors - a->hif.hif_errors), (unsigned long)(b->hif.errors - a->hif.errors),
            (unsigned long)(b->hif.secure_calls - a->hif.secure_calls), (unsigned long)(b->hif.ns_overlap - a->hif.ns_overlap),
            (unsigned long)(b->hif.hif_reads - a->hif.hif_reads), (unsigned long)(b->hif.hif_writes - a->hif.hif_writes),
            (unsigned long)(b->hif.reads - a->hif.reads), (unsigned long)(b->hif.writes - a->hif.writes),
            (unsigned long)(b->audio.underruns - a->audio.underruns), (unsigned long)(b->audio.recoveries - a->audio.recoveries),
            (unsigned long)(b->audio.errors - a->audio.errors), (unsigned long)b->audio.min_ring,
            (unsigned long long)((b->audio.silent_us - a->audio.silent_us) / 1000U), (unsigned long)b->erase_no_gap,
            (unsigned long)(b->sys.spi_errors - a->sys.spi_errors),
            (unsigned long)(b->sys.frames - a->sys.frames), (unsigned long)(a->sys.gap_us / 1000),
            (unsigned long)(b->sys.gap_us / 1000), (unsigned long)(b->sys.missed - a->sys.missed),
            (unsigned long)(b->uart - a->uart));
        if (added > 0 && (size_t)added < sizeof(flash_stress_text) - 2 - (size_t)n) { n += added; }
#if CC35_ERASE_AUDIO == 2
        n += audio_erase_format_status(flash_stress_text + n, sizeof(flash_stress_text) - 2 - (size_t)n,
                                       &b->erase_irq);
#endif
        const flash_stress_hist_t *hist[] = {&flash_stress_published.erase, &flash_stress_published.write};
        const char *names[] = {"erase", "write"};
        for (unsigned h = 0; h < 2; ++h) {
            for (unsigned i = 0; i < 7; ++i) {
                added = snprintf(flash_stress_text + n, sizeof(flash_stress_text) - 2 - (size_t)n,
                    " %s_hist%u=%lu", names[h], i, (unsigned long)hist[h]->bins[i]);
                if (added > 0 && (size_t)added < sizeof(flash_stress_text) - 2 - (size_t)n) { n += added; }
            }
        }
    }
    if (!n) { strcpy(flash_stress_text, "FLASH STRESS ERROR format"); n = (int)strlen(flash_stress_text); }
    memcpy(flash_stress_text + n, "\r\n", 3);
    (void)xTaskResumeAll();
    /* The lock, not a stack copy, keeps the line intact during the blocking
     * write: the console task has ~1.5 KiB of stack left (M1), less than a line. */
    cc35_console_write(flash_stress_text);
    xSemaphoreGive(flash_stress_report_lock);
}
static void flash_stress_run(void)
{
    flash_stress_erase_no_gap = 0;
#if CC35_ERASE_AUDIO == 2
    audio_erase_reset_status();
#endif
    flash_stress_health_t before;
    flash_stress_health(&before);
    taskENTER_CRITICAL(); flash_stress_before = before; taskEXIT_CRITICAL();
    memset(&flash_stress_core, 0, sizeof(flash_stress_core));
    flash_stress_core.config = flash_stress_config;
    flash_stress_core.previous_us = flash_stress_us(NULL);
    uint32_t physical, logical;
    const char *reason = asset_flash_store_layout(&physical, &logical) ? NULL : "layout";
    if (!reason) {
        XMEM_Params params = {0};
        params.regionBase = physical; params.regionStartAddr = logical; params.regionSize = ASSET_STORE_REGION_BYTES;
        XMEMWFF3_init(); flash_stress_handle = XMEMWFF3_open(&params);
        if (!flash_stress_handle) { reason = "open"; }
    }
    if (!reason) {
        reason = flash_stress_begin(&flash_stress_core, &flash_stress_config, &flash_stress_io,
            flash_stress_buffer, asset_player_reset_pending());
    } else { ++flash_stress_core.xmem_errors; }
    if (flash_stress_core.invalidated) { atomic_store(&flash_stress_store_invalid, 1); }
    char line[256];
    snprintf(line, sizeof(line), "FLASH STRESS start mode=%s passes=%lu sectors=%lu gap_ms=%lu chunk=%lu store=%s reason=%s\r\n",
        flash_stress_config.read_only ? "read" : "rw", (unsigned long)flash_stress_config.passes,
        (unsigned long)flash_stress_config.sectors, (unsigned long)flash_stress_config.gap_ms,
        (unsigned long)flash_stress_config.chunk, flash_stress_core.invalidated ? "invalidated" : "unchanged", reason ? reason : "none");
    cc35_console_write(line); flash_stress_publish();
    while (!reason && flash_stress_core.running) {
        flash_stress_step(&flash_stress_core, &flash_stress_io, flash_stress_buffer, atomic_load(&flash_stress_stop));
        flash_stress_publish();
        if (flash_stress_core.running && flash_stress_config.gap_ms && !atomic_load(&flash_stress_stop)) {
            vTaskDelay(pdMS_TO_TICKS(flash_stress_config.gap_ms) + 1);
        }
    }
    if (flash_stress_handle) { (void)XMEMWFF3_close(flash_stress_handle); flash_stress_handle = NULL; }
    flash_stress_sample_time(&flash_stress_core, &flash_stress_io); flash_stress_publish();
    flash_stress_report("DONE"); atomic_store(&flash_stress_active, 0);
}
static void flash_stress_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        flash_stress_run();
    }
}
int flash_stress_command(const char *line)
{
    char words[8][24] = {{0}};
    unsigned count = 0;
    while (isspace((unsigned char)*line)) { ++line; }
    if (strncmp(line, "FLASH", 5) || (line[5] && !isspace((unsigned char)line[5]))) { return 0; }
    while (*line && count < 8) {
        unsigned n = 0;
        while (isspace((unsigned char)*line)) { ++line; }
        if (!*line) { break; }
        while (*line && !isspace((unsigned char)*line)) {
            if (n == 23) { goto invalid; }
            words[count][n++] = (char)toupper((unsigned char)*line++);
        }
        ++count;
    }
    if (*line || count < 3 || strcmp(words[1], "STRESS")) { goto invalid; }
    /* Only the console task gets here, and it always does before the worker
     * exists, so lazy creation cannot race. */
    if (!flash_stress_report_lock) {
        flash_stress_report_lock = xSemaphoreCreateMutexStatic(&flash_stress_report_lock_buffer);
    }
    if (count == 3 && !strcmp(words[2], "STATUS")) { flash_stress_report("STATUS"); return 1; }
    if (count == 3 && !strcmp(words[2], "STOP")) { atomic_store(&flash_stress_stop, 1); return 1; }
    if (flash_stress_running() || asset_player_reset_pending()) {
        cc35_console_write("FLASH STRESS refused reason=running_or_handoff_pending\r\n"); return 1;
    }
    unsigned first = !strcmp(words[2], "READ") ? 3U : 2U;
    if (count <= first || count > first + (first == 3 ? 2U : 4U)) { goto invalid; }
    uint32_t values[] = {0, FLASH_STRESS_SECTORS, 0, 256};
    for (unsigned i = first; i < count; ++i) {
        char *end;
        if (!isdigit((unsigned char)words[i][0])) { goto invalid; }
        unsigned long n = strtoul(words[i], &end, 10);
        if (*end || n > 1000000) { goto invalid; }
        values[i - first] = (uint32_t)n;
    }
    if (!values[0] || values[0] > 10000 || !values[1] || values[1] > FLASH_STRESS_SECTORS || values[2] > 60000 ||
        (values[3] != 256 && values[3] != 1024 && values[3] != 4096)) { goto invalid; }
    flash_stress_config = (flash_stress_config_t){values[0], values[1], values[2], values[3], first == 3};
    if (!flash_stress_task_handle) {
        flash_stress_task_handle = xTaskCreateStatic(flash_stress_task, "flash_stress", sizeof(flash_stress_stack) / sizeof(StackType_t),
            NULL, 0, flash_stress_stack, &flash_stress_tcb);
        if (!flash_stress_task_handle) { cc35_console_write("FLASH STRESS refused reason=task\r\n"); return 1; }
    }
    atomic_store(&flash_stress_stop, 0); atomic_store(&flash_stress_active, 1);
    xTaskNotifyGive(flash_stress_task_handle); return 1;
invalid:
    cc35_console_write("FLASH STRESS usage: <passes=1..10000> [sectors=1..320] [gap_ms=0..60000] [chunk=256|1024|4096] | READ <passes> [sectors] | STATUS | STOP\r\n");
    return 1;
}
