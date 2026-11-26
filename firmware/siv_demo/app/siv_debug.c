/* Boot bisect for the silent plain start (docs/tasks/BOARD-DAY1-siv-boot-handoff-2.md).
 * Built only with SIV_DEBUG_CFLAGS=-DSIV_DEBUG_TRACE. A plain start can't be attached, so
 * progress and fault state go to RAM that the demo never uses otherwise (DTCM, top of
 * PSRAM) and are read after a later debug attach that does not reprogram. */
#include "siv_debug.h"

typedef int siv_debug_unit;

#ifdef SIV_DEBUG_TRACE
#include <ti/devices/cc35xx/driverlib/interrupt.h>
#include <ti/devices/cc35xx/inc/hw_ints.h>

#define SIV_DEBUG_MAGIC 0x53495644u
#define SIV_DEBUG_WORDS 128u

/* 0 magic, 1 boots, 2 stage, 3 faults, 4 exc_return, 5 sp, 6..13 stacked r0 r1 r2 r3 r12 lr pc xpsr,
 * 14 CFSR, 15 HFSR, 16 MMFAR, 17 BFAR, 18 SFSR, 19 SFAR, 20 ICSR, 21 VTOR at fault, 22 VTOR at main,
 * 23 CONTROL at main, 24 MSP at main, 32..95 first 256 bytes of the boot report. */
#define SIV_DEBUG_DTCM ((volatile uint32_t *)0x2000FE00u)
#define SIV_DEBUG_PSRAM ((volatile uint32_t *)0x607FF000u)
#define SIV_DEBUG_REG(a) (*(volatile uint32_t *)(a))

/* Everything a fault touches runs from CRAM: flash may be the thing that faulted. */
__attribute__((section(".TI.ramfunc"), used)) void siv_debug_fault_c(uint32_t *frame, uint32_t exc_return)
{
    volatile uint32_t *r = SIV_DEBUG_DTCM;
    r[3] += 1u;
    r[4] = exc_return;
    r[5] = (uint32_t)frame;
    for (uint32_t i = 0; i < 8u; ++i) {
        r[6u + i] = frame[i];
    }
    r[14] = SIV_DEBUG_REG(0xE000ED28u);
    r[15] = SIV_DEBUG_REG(0xE000ED2Cu);
    r[16] = SIV_DEBUG_REG(0xE000ED34u);
    r[17] = SIV_DEBUG_REG(0xE000ED38u);
    r[18] = SIV_DEBUG_REG(0xE000EDE4u);
    r[19] = SIV_DEBUG_REG(0xE000EDE8u);
    r[20] = SIV_DEBUG_REG(0xE000ED04u);
    r[21] = SIV_DEBUG_REG(0xE000ED08u);
    r[2] = 0xF0u | (r[2] & 0xFu);
    for (;;) {
    }
}

__attribute__((naked, section(".TI.ramfunc"))) void siv_debug_fault(void)
{
    __asm volatile("tst lr, #4\n"
                   "ite eq\n"
                   "mrseq r0, msp\n"
                   "mrsne r0, psp\n"
                   "mov r1, lr\n"
                   "b siv_debug_fault_c\n");
}

static void siv_debug_store(uint32_t index, uint32_t value)
{
    SIV_DEBUG_DTCM[index] = value;
    SIV_DEBUG_PSRAM[index] = value;
}

void siv_debug_begin(void)
{
    volatile uint32_t *r = SIV_DEBUG_DTCM;
    uint32_t boots = r[0] == SIV_DEBUG_MAGIC ? r[1] + 1u : 1u;
    /* IntRegister moves the table to CRAM first, so these entries survive later HwiP use.
     * Installed before the first PSRAM store in case PSRAM is what faults. */
    IntRegister(INT_NMI_FAULT, siv_debug_fault);
    IntRegister(INT_HARD_FAULT, siv_debug_fault);
    IntRegister(INT_MEMMANAGE_FAULT, siv_debug_fault);
    IntRegister(INT_BUS_FAULT, siv_debug_fault);
    IntRegister(INT_USAGE_FAULT, siv_debug_fault);
    IntRegister(7, siv_debug_fault);
    for (uint32_t i = 0; i < SIV_DEBUG_WORDS; ++i) {
        siv_debug_store(i, 0);
    }
    siv_debug_store(0, SIV_DEBUG_MAGIC);
    siv_debug_store(1, boots);
    siv_debug_store(2, 1u);
    uint32_t control, msp;
    __asm volatile("mrs %0, control" : "=r"(control));
    __asm volatile("mrs %0, msp" : "=r"(msp));
    siv_debug_store(22, SIV_DEBUG_REG(0xE000ED08u));
    siv_debug_store(23, control);
    siv_debug_store(24, msp);
    const volatile uint32_t *report = (const volatile uint32_t *)0x28000100u;
    for (uint32_t i = 0; i < 64u; ++i) {
        siv_debug_store(32u + i, report[i]);
    }
}

void siv_debug_stage(uint32_t stage)
{
    siv_debug_store(2, stage);
}
#endif
