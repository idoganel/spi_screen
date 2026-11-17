#ifndef TEST_IDLE_FREERTOS_H
#define TEST_IDLE_FREERTOS_H
#include <stdint.h>
void test_idle_enter(void);
void test_idle_exit(void);
#define taskENTER_CRITICAL() test_idle_enter()
#define taskEXIT_CRITICAL() test_idle_exit()
#endif
