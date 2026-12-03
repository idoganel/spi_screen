#ifndef CC35_IDLE_H
#define CC35_IDLE_H
#include <stdint.h>
#if defined(SPI_TARGET_CC35)
#include "prof.h"
#include "sys_stats.h"
#define configGENERATE_RUN_TIME_STATS 1
#define configRUN_TIME_COUNTER_TYPE uint64_t
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() ((void)0)
#define portGET_RUN_TIME_COUNTER_VALUE() prof_runtime_ticks()
#if !CC35_OTA_LITE
#define traceTASK_CREATE(task) sys_stats_task_create((void *)(task), (uint32_t)(((task)->pxEndOfStack - (task)->pxStack + 1) * sizeof(StackType_t)))
#if CC35_SYS_TASKLOG
/* SysConfig owns the TI POSIX cleanup hook. Run both before FreeRTOS frees the TCB. */
#include <FreeRTOSConfig.h>
#undef traceTASK_DELETE
#define traceTASK_DELETE(task) do { sys_stats_task_delete((void *)(task)); PTLS_taskDeleteHook(task); } while (0)
#endif
#endif
#endif
void cc35_idle_hook(void);
void cc35_idle_switch(void *task, uint32_t tick);
uint32_t cc35_idle_ticks(void);
/* Injected before the generated RTOS configuration; no SDK files are changed. */
#define traceTASK_SWITCHED_IN() cc35_idle_switch((void *)pxCurrentTCB, (uint32_t)xTickCount)
#endif
