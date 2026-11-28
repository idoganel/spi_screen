/* Adapted from doom_cc35 bringup.c: one task and DMEM-staged UART I/O. */
#include "bringup.h"
#include <stdio.h>
#include <string.h>
#include <FreeRTOS.h>
#include <task.h>
#include <semphr.h>
static SemaphoreHandle_t cc35_console_mutex;
#include <ti/drivers/Board.h>
#include <ti/drivers/GPIO.h>
#include <ti/drivers/Power.h>
#include <ti/drivers/dpl/HwiP.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(driverlib/dcache.h)
#include <ti/drivers/UART2.h>
#include "ti_drivers_config.h"

_Static_assert(CC35_CONSOLE_BAUD >= 115200 && CC35_CONSOLE_BAUD <= 4000000,
    "CC35_CONSOLE_BAUD must be 115200..4000000");
static UART2_Handle cc35_uart;
#if CC35_FLASH_RADIO_TEST
static volatile uint32_t cc35_uart_overruns;
static void cc35_uart_event(UART2_Handle handle, uint32_t event, uint32_t data, void *arg)
{
    (void)handle; (void)arg;
    if (event & UART2_EVENT_OVERRUN) { cc35_uart_overruns = data; }
}
uint32_t cc35_console_overruns(void) { return cc35_uart_overruns; }
#endif
static char cc35_tx[256] __attribute__((section(".internalRAM.bss"), aligned(4)));
static uint8_t cc35_rx __attribute__((section(".internalRAM.bss"), aligned(4)));
static uint8_t cc35_rx_bulk[512] __attribute__((section(".internalRAM.bss"), aligned(4)));
extern unsigned char st7789_dtcm_begin[], st7789_dtcm_end[], st7789_dtcm_alloc_end[];
extern unsigned char st7789_dmem_begin[], st7789_dmem_end[], st7789_dmem_alloc_end[];
#if CC35_WIFI
extern unsigned char wifi_dmem_alloc_end[];
#endif

static void cc35_fail(void)
{
    GPIO_write(CONFIG_LED_RED, CONFIG_GPIO_LED_ON);
    taskDISABLE_INTERRUPTS();
    for (;;) { }
}

void cc35_start(void (*task)(void *))
{
    Board_init();
    GPIO_init();
    if (xTaskCreate(task, "lcd_console", 4096 / sizeof(StackType_t), NULL, CC35_PRIO_MEDIA, NULL) != pdPASS) {
        cc35_fail();
    }
    vTaskStartScheduler();
    cc35_fail();
}

void cc35_console_init(void)
{
    cc35_console_mutex = xSemaphoreCreateMutex();
    if (!cc35_console_mutex) { cc35_fail(); }
    if (cc35_console_reopen(CC35_CONSOLE_BAUD) != 0) { cc35_fail(); }
}

int cc35_console_reopen(uint32_t baud)
{
    UART2_Params params;
    UART2_Params_init(&params);
    if (cc35_uart) { UART2_close(cc35_uart); cc35_uart = NULL; }
    params.baudRate = baud;
    params.writeMode = UART2_Mode_BLOCKING;
    params.readMode = UART2_Mode_NONBLOCKING;
#if CC35_FLASH_RADIO_TEST
    params.eventMask = UART2_EVENT_OVERRUN;
    params.eventCallback = cc35_uart_event;
#endif
    cc35_uart = UART2_open(CONFIG_UART_CONSOLE, &params);
    if (cc35_uart == NULL) { return -1; }
    UART2_rxEnable(cc35_uart);
    return 0;
}

size_t cc35_console_read_bytes(void *bytes, size_t capacity)
{
    size_t count = 0;
    if (capacity > sizeof(cc35_rx_bulk)) { capacity = sizeof(cc35_rx_bulk); }
    (void)UART2_read(cc35_uart, cc35_rx_bulk, capacity, &count);
    memcpy(bytes, cc35_rx_bulk, count);
    return count;
}

void cc35_console_write(const char *text)
{
    if (cc35_console_mutex) { xSemaphoreTake(cc35_console_mutex, portMAX_DELAY); }
    size_t remaining = strlen(text);
    while (remaining) {
        size_t n = remaining < sizeof(cc35_tx) ? remaining : sizeof(cc35_tx);
        size_t sent = 0;
        memcpy(cc35_tx, text, n);
        if (UART2_write(cc35_uart, cc35_tx, n, &sent) != UART2_STATUS_SUCCESS || sent == 0) {
            cc35_fail();
        }
        text += sent;
        remaining -= sent;
    }
    if (cc35_console_mutex) { xSemaphoreGive(cc35_console_mutex); }
}

int cc35_console_read(uint8_t *byte)
{
    size_t count = 0;
    (void)UART2_read(cc35_uart, &cc35_rx, 1, &count);
    if (count) { *byte = cc35_rx; }
    return count != 0;
}

void cc35_delay_ms(uint32_t ms)
{
    /* An extra tick covers the partial first tick of hardware reset delays. */
    vTaskDelay(pdMS_TO_TICKS(ms) + 1);
}

void cc35_cache_flush(void)
{
    /* Whole-D-cache flush must not race interrupt handlers that touch cached
     * memory (Wi-Fi HIF, UART, SPI callbacks): the SDK's own XMEM users and
     * doom_cc35 always run it under HwiP_disable (doom docs/udma.md). */
    uintptr_t key = HwiP_disable();
    DCacheFlush();
    HwiP_restore(key);
}

void cc35_system_reset(void)
{
    /* UART2 blocking write returns once the DMA has queued the last byte; the
     * 16-byte TX FIFO needs ~1.4 ms more at 115200 baud, and there is no flush call. */
    cc35_console_write("RESET soft reset via Power_reset\r\n");
    cc35_delay_ms(20);
    /* Dirty PSRAM lines would be lost: the retained pack must reach the array.
     * Same interrupt-masked flush as everywhere else (an unmasked DCacheFlush
     * with Wi-Fi running hung the board on 2026-11-18). */
    cc35_cache_flush();
    /* Power_reset() is RSTCTL.SOCAON, the reset doom_cc35 proved keeps PSRAM above
     * the first 4 KiB (chip-limits #13). CMSIS NVIC_SystemReset would only request
     * a core reset and its effect on the PSRAM controller is unverified. */
    Power_reset();
    for (;;) { }
}

void cc35_memory_report(void)
{
    char text[240];
    uintptr_t dtcm_used = (uintptr_t)st7789_dtcm_alloc_end - (uintptr_t)st7789_dtcm_begin;
    uintptr_t dmem_used = (uintptr_t)st7789_dmem_alloc_end - (uintptr_t)st7789_dmem_begin;
#if CC35_WIFI
    uintptr_t wifi_used = (uintptr_t)wifi_dmem_alloc_end - (uintptr_t)st7789_dmem_begin;
    if (wifi_used > dmem_used) { dmem_used = wifi_used; }
#endif
    TaskStatus_t task_status;
    vTaskGetInfo(NULL, &task_status, pdTRUE, eInvalid);
    snprintf(text, sizeof(text),
        "MEM DTCM used=%lu free=%lu DMEM used=%lu free=%lu heap_free=%lu heap_min=%lu console_stack_free_min=%lu/4096\r\n",
        (unsigned long)dtcm_used,
        (unsigned long)((uintptr_t)st7789_dtcm_end - (uintptr_t)st7789_dtcm_alloc_end),
        (unsigned long)dmem_used,
        (unsigned long)((uintptr_t)st7789_dmem_end - (uintptr_t)st7789_dmem_begin - dmem_used),
        (unsigned long)xPortGetFreeHeapSize(), (unsigned long)xPortGetMinimumEverFreeHeapSize(),
        (unsigned long)(task_status.usStackHighWaterMark * sizeof(StackType_t)));
    cc35_console_write(text);
}
