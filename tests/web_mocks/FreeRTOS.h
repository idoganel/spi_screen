#ifndef TEST_FREERTOS_H
#define TEST_FREERTOS_H
#include <stdint.h>
typedef void *TaskHandle_t;
typedef uint32_t StackType_t;
typedef struct { unsigned usStackHighWaterMark; } TaskStatus_t;
#define portTICK_PERIOD_MS 1U
#define pdPASS 1
#define pdTRUE 1
#define eInvalid 0
#endif
