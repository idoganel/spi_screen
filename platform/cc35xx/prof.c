#include <FreeRTOS.h>
#include <task.h>
#include "prof.h"
#include "sys_metrics.h"
#include <ti/drivers/dpl/HwiP.h>
#include <ti/drivers/dpl/TimestampP.h>

static sys_counter_t prof_runtime_counter;
uint64_t prof_runtime_ticks(void)
{
    uintptr_t key = HwiP_disable();
    uint64_t result = sys_counter_extend(&prof_runtime_counter, TimestampP_getNative32());
    HwiP_restore(key);
    return result;
}

static uint32_t prof_measured_hz;
static uint32_t prof_active_source;
static uint32_t prof_reload;

#define PROF_REG(address) (*(volatile uint32_t *)UINT32_C(address))

uint32_t prof_cycles(void)
{
    __asm volatile ("dsb\n\tisb" ::: "memory");
    if (prof_active_source == 1) {
        return PROF_REG(0xe0001004);
    }
    return prof_systick_cycles();
}

uint32_t prof_systick_cycles(void)
{
    TickType_t before, after;
    uint32_t value, pending;
    /* tick/VAL/tick alone misses a reload whose ISR has not run yet. Reject
     * pending SysTick and VAL=0 as well as changed ticks, then retry with
     * interrupts enabled so the ISR can finish. Do not consume COUNTFLAG:
     * FreeRTOS's tickless implementation owns it. This is task-only code.
     * A pending interrupt after VAL is conservative; one after pending is
     * detected by the second tick read or leaves a valid pre-reload sample. */
    do {
        before = xTaskGetTickCount();
        value = PROF_REG(0xe000e018);
        pending = PROF_REG(0xe000ed04) & (UINT32_C(1) << 26);
        after = xTaskGetTickCount();
    } while (before != after || pending != 0 || value == 0);
    return (uint32_t)before * (prof_reload + 1) + (prof_reload - value);
}

uint32_t prof_source(void)
{
    return prof_active_source;
}

int prof_init(void)
{
    volatile uint32_t *demcr = (volatile uint32_t *)UINT32_C(0xe000edfc);
    volatile uint32_t *ctrl = (volatile uint32_t *)UINT32_C(0xe0001000);
    uint32_t before;
    TickType_t start;
    TickType_t ticks = pdMS_TO_TICKS(1000);

    prof_active_source = 0;
    prof_measured_hz = 0;
    prof_reload = PROF_REG(0xe000e014);
    /* Validate the scheduler's processor-clock, 1 ms time base. Never
     * reconfigure SysTick behind FreeRTOS's back. */
    if ((PROF_REG(0xe000e010) & 7u) != 7u ||
        prof_reload != configCPU_CLOCK_HZ / configTICK_RATE_HZ - 1 || ticks == 0) {
        return -1;
    }
    /* Nonsecure debug policy can leave CYCCNT readable but stopped. A secure
     * access fault still requires board diagnosis; TRCENA grants no access. */
    *demcr |= UINT32_C(1) << 24;
    prof_active_source = 2;
    if ((*ctrl & (UINT32_C(1) << 25)) == 0) {
        *ctrl |= 1u;
        before = PROF_REG(0xe0001004);
        for (unsigned i = 0; i < 256; ++i) {
            __asm volatile ("nop");
        }
        if (PROF_REG(0xe0001004) != before) {
            prof_active_source = 1;
        }
    }

    /* Stay runnable: sleeping the task could stop CYCCNT in low-power idle
     * and miscalibrate CPU frequency. Align both samples to tick boundaries;
     * interrupts stay enabled throughout this one-second boot measurement.
     * configUSE_TICKLESS_IDLE=1 in the SDK; keeping this task runnable also
     * prevents SysTick reprogramming. The benchmark/RX loops do the same. */
    start = xTaskGetTickCount();
    while (xTaskGetTickCount() == start) {
    }
    start = xTaskGetTickCount();
    before = prof_cycles();
    while ((TickType_t)(xTaskGetTickCount() - start) < ticks) {
    }
    prof_measured_hz = (uint32_t)((uint64_t)(prof_cycles() - before) *
                                 configTICK_RATE_HZ / ticks);
    return prof_measured_hz == 0 ? -1 : 0;
}

uint32_t prof_hz(void)
{
    return prof_measured_hz;
}

uint32_t prof_cycles_to_us(uint32_t delta)
{
    return prof_measured_hz == 0 ? 0 :
        (uint32_t)((uint64_t)delta * 1000000 / prof_measured_hz);
}
