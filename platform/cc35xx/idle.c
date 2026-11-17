#include "idle.h"
#include <FreeRTOS.h>
#include <task.h>

static void *cc35_idle_task;
static volatile uint32_t cc35_idle_total;
static uint32_t cc35_idle_start;
static int cc35_idle_running;

void cc35_idle_hook(void)
{
    if(!cc35_idle_task) {
        taskENTER_CRITICAL();
        cc35_idle_task = xTaskGetCurrentTaskHandle();
        cc35_idle_start = (uint32_t)xTaskGetTickCount();
        cc35_idle_running = 1;
        taskEXIT_CRITICAL();
    }
}

void cc35_idle_switch(void *task, uint32_t tick)
{
    /* Scheduler context, interrupts masked. Use its tick directly: the cycle
     * source retries pending SysTick and must never be called here. */
    if(cc35_idle_running) cc35_idle_total += tick - cc35_idle_start;
    cc35_idle_running = cc35_idle_task && task == cc35_idle_task;
    cc35_idle_start = tick;
}

uint32_t cc35_idle_ticks(void)
{
    taskENTER_CRITICAL();
    uint32_t total = cc35_idle_total;
    if(cc35_idle_running) total += (uint32_t)xTaskGetTickCount() - cc35_idle_start;
    taskEXIT_CRITICAL();
    return total;
}
