#include "FreeRTOS.h"
TaskHandle_t xTaskCreateStatic(void (*entry)(void *), const char *name, unsigned words,
    void *arg, unsigned priority, StackType_t *stack, StaticTask_t *tcb);
void xTaskNotifyGive(TaskHandle_t task);
unsigned ulTaskNotifyTake(int clear, uint32_t ticks);
void vTaskDelay(uint32_t ticks);
void vTaskSuspendAll(void);
int xTaskResumeAll(void);
