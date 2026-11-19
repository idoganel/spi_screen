#include "FreeRTOS.h"
typedef struct { int taken; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buffer);
int xSemaphoreTake(SemaphoreHandle_t lock, uint32_t ticks);
int xSemaphoreGive(SemaphoreHandle_t lock);
