#ifndef TEST_STRESS_FREERTOS_H
#define TEST_STRESS_FREERTOS_H
#include <stdint.h>
typedef void *TaskHandle_t;
typedef uint32_t StackType_t;
typedef struct { uint32_t words[48]; } StaticTask_t;
#define pdTRUE 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(x) (x)
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)
#endif
