#include "spi0_guard.h"
#if CC35_XFLASH || CC35_LED_POC
#include <FreeRTOS.h>
#include <semphr.h>
#include <task.h>
#include <ti/devices/cc35xx/inc/hw_types.h>
#include <ti/devices/cc35xx/inc/hw_memmap.h>
#include <ti/devices/cc35xx/inc/hw_systim.h>
static StaticSemaphore_t spi0_guard_storage;
static SemaphoreHandle_t spi0_guard_mutex;
uint32_t spi0_guard_take(void)
{
    taskENTER_CRITICAL();
    if (!spi0_guard_mutex) { spi0_guard_mutex = xSemaphoreCreateMutexStatic(&spi0_guard_storage); }
    taskEXIT_CRITICAL();
    if (xSemaphoreTake(spi0_guard_mutex, 0) == pdTRUE) { return 0; }
    uint32_t begin = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
    (void)xSemaphoreTake(spi0_guard_mutex, portMAX_DELAY);
    return HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) - begin;
}
void spi0_guard_give(void) { (void)xSemaphoreGive(spi0_guard_mutex); }
#endif
