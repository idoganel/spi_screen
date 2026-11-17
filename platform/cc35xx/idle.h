#ifndef CC35_IDLE_H
#define CC35_IDLE_H
#include <stdint.h>
void cc35_idle_hook(void);
void cc35_idle_switch(void *task, uint32_t tick);
uint32_t cc35_idle_ticks(void);
/* Injected before the generated RTOS configuration; no SDK files are changed. */
#define traceTASK_SWITCHED_IN() cc35_idle_switch((void *)pxCurrentTCB, (uint32_t)xTickCount)
#endif
