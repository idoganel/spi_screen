#include "idle.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)
static uint32_t test_idle_tick;
static int test_idle_depth;
static int test_idle_task;
void test_idle_enter(void) { ++test_idle_depth; }
void test_idle_exit(void) { CHECK(test_idle_depth == 1); --test_idle_depth; }
void *xTaskGetCurrentTaskHandle(void) { return &test_idle_task; }
uint32_t xTaskGetTickCount(void) { return test_idle_tick; }
int main(void)
{
    int other_task;
    cc35_idle_switch(&other_task, 0);
    CHECK(cc35_idle_ticks() == 0);
    test_idle_tick = 5;
    cc35_idle_hook();
    cc35_idle_switch(&other_task, 8);
    CHECK(cc35_idle_ticks() == 3);
    cc35_idle_switch(&test_idle_task, 10);
    test_idle_tick = 15;
    CHECK(cc35_idle_ticks() == 8);
    CHECK(cc35_idle_ticks() == 8);
    cc35_idle_switch(&other_task, 15);
    CHECK(cc35_idle_ticks() == 8);
    cc35_idle_switch(&test_idle_task, UINT32_MAX - 2);
    cc35_idle_switch(&other_task, 2);
    CHECK(cc35_idle_ticks() == 13 && test_idle_depth == 0);
    puts("idle task identity, running snapshot, task switches and tick wrap passed");
    return 0;
}
