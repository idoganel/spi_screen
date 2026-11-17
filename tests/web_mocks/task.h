#include "FreeRTOS.h"
uint32_t xTaskGetTickCount(void);
int xTaskCreate(void (*entry)(void *), const char *name, unsigned words, void *arg, unsigned priority, TaskHandle_t *handle);
void vTaskDelete(void *task);
void vTaskGetInfo(TaskHandle_t task, TaskStatus_t *status, int scan, int state);
