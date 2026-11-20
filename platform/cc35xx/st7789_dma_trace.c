#include "st7789_dma_diag.h"
#if CC35_DMA_TRACE
#include <FreeRTOS.h>
#include <task.h>
#include <ti/drivers/dpl/HwiP.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(driverlib/interrupt.h)
#include DeviceFamily_constructPath(inc/hw_types.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_systim.h)
#include DeviceFamily_constructPath(cmsis/core/core_cm33.h)

/* ARMv8-M DWT: word address write match, debug-event action (not trace).
 * MATCH 0b0101 = data address, writes (0b0110 is reads: the first board
 * self-test failed with it). No v7-M MASK/DATAVMATCH fields on this core. */
#define ST7789_DWT_WRITE (5u | (1u << 4) | (2u << 10))
#define ST7789_DWT_COMP(i) HWREG(0xe0001020u + (i) * 16u)
#define ST7789_DWT_FUNC(i) HWREG(0xe0001028u + (i) * 16u)
static st7789_dma_trace_t st7789_trace;
static uint32_t st7789_watch[ST7789_TRACE_WATCHES];
static uint32_t st7789_watch_channel[ST7789_TRACE_WATCHES];
static uint32_t st7789_watch_mask[ST7789_TRACE_WATCHES];
static uint32_t st7789_watch_previous[ST7789_TRACE_WATCHES];
static uint32_t st7789_trace_spi;
static const volatile int *st7789_trace_active;
static volatile uint32_t st7789_trace_probe;
static uint32_t st7789_trace_testing, st7789_trace_initialized;
extern unsigned char st7789_cancel_pc_begin[], st7789_cancel_pc_end[];

void DebugMon_Handler(void);

/* Kept out of line for disassembly/cost inspection. No FreeRTOS API that
 * masks IRQs or mutates kernel state is legal at this exception priority. */
__attribute__((used, noinline)) void st7789_dma_monitor(uint32_t *stack, uint32_t exc_return)
{
    uint32_t entry_us = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U);
    /* Core words are first even in an extended/lazy FP frame (SDK
     * ExceptionArmV8M.c / Exception_ExceptionContext use the same offsets).
     * No FP instructions here: never force lazy stacking. */
    for (unsigned i = 0; i < st7789_trace.used; ++i) {
        uint32_t function = ST7789_DWT_FUNC(i); /* MATCHED is read-to-clear. */
        if (!(function & DWT_FUNCTION_MATCHED_Msk)) { continue; }
        if (st7789_trace_testing) { ++st7789_trace.self_test; continue; }
        uint32_t channel = st7789_watch_channel[i];
        uint32_t base = 0x41a01000u + channel * 0x1000u;
        st7789_dma_event_t event;
        event.time_us = entry_us;
        event.address = st7789_watch[i];
        event.channel = channel;
        /* Exception entry plus these reads exceeds eight 80 MHz DMA clocks
         * without an open-ended RUN poll. Masked/delayed matches can coalesce. */
        event.sta = HWREG(base);
        event.tsta = HWREG(base + 0x14u);
        event.dmacr = HWREG(st7789_trace_spi + 0x114u);
        event.active = (uint32_t)*st7789_trace_active;
        event.value = event.previous = 0;
        if ((event.address & 0xfffu) != 0x10u) {
            event.value = HWREG(event.address) & st7789_watch_mask[i];
            event.previous = st7789_watch_previous[i];
            st7789_watch_previous[i] = event.value;
        }
        event.pc = stack[6]; event.lr = stack[5]; event.xpsr = stack[7];
        event.exc_return = exc_return;
        st7789_dma_class_t classification = st7789_dma_classify(&event,
            (uint32_t)st7789_cancel_pc_begin, (uint32_t)st7789_cancel_pc_end);
        if (classification == ST7789_DMA_START) { ++st7789_trace.ring.starts; continue; }
        if (classification == ST7789_DMA_IGNORE) { continue; }
        /* Keep task-name clearing/copying off the common RUN path. */
        for (unsigned n = 0; n < ST7789_TRACE_TASK; ++n) { event.task[n] = 0; }
        if (!(event.xpsr & 0x1ffu)) {
            /* tasks.c pcTaskGetName(NULL) is a TCB pointer/name getter only;
             * in interrupted thread mode the current TCB cannot be switching. */
            const char *name = pcTaskGetName(NULL);
            for (unsigned n = 0; n + 1u < ST7789_TRACE_TASK && name[n]; ++n) { event.task[n] = name[n]; }
        }
        st7789_dma_record(&st7789_trace.ring, &event, classification);
    }
    SCB->DFSR = SCB_DFSR_DWTTRAP_Msk;
    uint32_t elapsed = HWREG(SYSTIM_BASE + SYSTIM_O_TIME1U) - entry_us;
    if (elapsed > st7789_trace.handler_max_us) { st7789_trace.handler_max_us = elapsed; }
}

__attribute__((naked)) void DebugMon_Handler(void)
{
    __asm volatile (
        "tst lr, #4\n"
        "ite eq\n"
        "mrseq r0, msp\n"
        "mrsne r0, psp\n"
        "mov r1, lr\n"
        "b st7789_dma_monitor\n");
}

static void st7789_dma_watch(unsigned index, uint32_t address, unsigned channel)
{
    st7789_watch[index] = address;
    st7789_watch_channel[index] = channel;
    st7789_watch_mask[index] = UINT32_MAX;
    ST7789_DWT_FUNC(index) = 0;
    ST7789_DWT_COMP(index) = address;
    ST7789_DWT_FUNC(index) = ST7789_DWT_WRITE;
}

void st7789_dma_trace_init(unsigned tx, unsigned rx, uint32_t spi_base, const volatile int *active)
{
    /* Retry only after "debugger attached" (reason 2): the probe resumes the
     * core, clears C_DEBUGEN and detaches; the next SPI open (LCD SPEED)
     * then arms the monitor while the TI debug token keeps DAUTHSTATUS open. */
    if (st7789_trace_initialized && st7789_trace.reason != 2) { return; }
    st7789_trace_initialized = 1;
    st7789_trace.reason = 0;
    st7789_trace_spi = spi_base;
    st7789_trace_active = active;
    st7789_trace.debugen = !!(DCB->DHCSR & DCB_DHCSR_C_DEBUGEN_Msk);
    st7789_trace.sdme = !!(DCB->DEMCR & DCB_DEMCR_SDME_Msk);
    /* Read only: this app must not change authentication or Secure routing. */
    st7789_trace.dauthctrl = DCB->DAUTHCTRL;
    st7789_trace.dauthstatus = DIB->DAUTHSTATUS;
    if (st7789_trace.debugen) { st7789_trace.reason = 2; return; }
    if (st7789_trace.sdme) { st7789_trace.reason = 3; return; }
    DCB->DEMCR |= DCB_DEMCR_TRCENA_Msk;
    st7789_trace.available = (DWT->CTRL & DWT_CTRL_NUMCOMP_Msk) >> DWT_CTRL_NUMCOMP_Pos;
    if (st7789_trace.available < 2) { st7789_trace.reason = 4; return; }
    unsigned count = st7789_trace.available;
    if (count > ST7789_TRACE_WATCHES) { count = ST7789_TRACE_WATCHES; }
    /* Do not steal comparators or an existing monitor from another owner. */
    if (DCB->DEMCR & DCB_DEMCR_MON_EN_Msk) { st7789_trace.reason = 5; return; }
    for (unsigned i = 0; i < count; ++i) {
        if (ST7789_DWT_FUNC(i) & DWT_FUNCTION_MATCH_Msk) { st7789_trace.reason = 5; return; }
    }
    uintptr_t key = HwiP_disable();
    IntRegister(12u, DebugMon_Handler);
    /* Priority zero preempts BASEPRI critical sections. PRIMASK, FAULTMASK,
     * NMI, HardFault and equal-priority IRQs can still delay it. */
    NVIC_SetPriority(DebugMonitor_IRQn, 0);
    st7789_trace.used = 1;
    st7789_trace_testing = 1;
    DCB->DEMCR |= DCB_DEMCR_MON_EN_Msk;
    st7789_dma_watch(0, (uint32_t)&st7789_trace_probe, tx);
    __DSB(); __ISB();
    HwiP_restore(key);
    st7789_trace_probe = 1;
    __DSB(); __ISB();
    /* Finite self-test catches RAZ/WI or blocked monitor delivery. */
    for (unsigned i = 0; i < 64; ++i) { __NOP(); }
    st7789_trace.test_dhcsr = DCB->DHCSR;
    st7789_trace.test_demcr = DCB->DEMCR;
    st7789_trace.test_mask = __get_PRIMASK() | (__get_BASEPRI() << 8) | (__get_IPSR() << 16) |
        (ST7789_DWT_FUNC(0) & DWT_FUNCTION_MATCHED_Msk ? 1u << 31 : 0u);
    key = HwiP_disable();
    ST7789_DWT_FUNC(0) = 0;
    st7789_trace_testing = 0;
    st7789_trace.mon_en = !!(DCB->DEMCR & DCB_DEMCR_MON_EN_Msk);
    if (!st7789_trace.self_test || !st7789_trace.mon_en) {
        st7789_trace.reason = 7;
        st7789_trace.used = 0;
        DCB->DEMCR &= ~DCB_DEMCR_MON_EN_Msk;
        SCB->DFSR = SCB_DFSR_DWTTRAP_Msk;
        DCB->DEMCR &= ~DCB_DEMCR_MON_PEND_Msk;
        HwiP_restore(key);
        return;
    }
    uint32_t addresses[ST7789_TRACE_WATCHES] = {
        0x41a01010u + tx * 0x1000u, 0x41a01010u + rx * 0x1000u,
        0x41a00000u + (tx / 8u) * 4u,
        0x41a0101cu + tx * 0x1000u, 0x41a0101cu + rx * 0x1000u,
        0x41a00000u + (rx / 8u) * 4u
    };
    st7789_trace.used = 0;
    for (unsigned i = 0; i < ST7789_TRACE_WATCHES && st7789_trace.used < count; ++i) {
        int duplicate = 0;
        for (unsigned j = 0; j < st7789_trace.used; ++j) {
            if (st7789_watch[j] == addresses[i]) { duplicate = 1; }
        }
        if (duplicate) { continue; }
        unsigned channel = i == 1 || i == 4 || i == 5 ? rx : tx;
        unsigned index = st7789_trace.used++;
        st7789_dma_watch(index, addresses[i], channel);
        if (i == 2 || i == 5) {
            uint32_t mask = 0;
            if (addresses[i] == 0x41a00000u + (tx / 8u) * 4u) { mask |= 15u << ((tx % 8u) * 4u); }
            if (addresses[i] == 0x41a00000u + (rx / 8u) * 4u) { mask |= 15u << ((rx % 8u) * 4u); }
            st7789_watch_mask[index] = mask;
        }
        if (i >= 2) { st7789_watch_previous[index] = HWREG(addresses[i]) & st7789_watch_mask[index]; }
        if (ST7789_DWT_COMP(index) != addresses[i] ||
            (ST7789_DWT_FUNC(index) & 0xc3fu) != ST7789_DWT_WRITE) {
            st7789_trace.reason = 6;
            break;
        }
    }
    if (st7789_trace.reason) {
        for (unsigned i = 0; i < st7789_trace.used; ++i) { ST7789_DWT_FUNC(i) = 0; }
        st7789_trace.used = 0;
        DCB->DEMCR &= ~DCB_DEMCR_MON_EN_Msk;
    } else { st7789_trace.enabled = 1; }
    __DSB(); __ISB();
    HwiP_restore(key);
}

void st7789_dma_trace_get(st7789_dma_trace_t *out, int clear)
{
    /* DebugMon priority zero can preempt BASEPRI: use PRIMASK for the short
     * ring copy. Events occurring here coalesce until interrupts unmask. */
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    st7789_trace.debugen = !!(DCB->DHCSR & DCB_DHCSR_C_DEBUGEN_Msk);
    st7789_trace.mon_en = !!(DCB->DEMCR & DCB_DEMCR_MON_EN_Msk);
    *out = st7789_trace;
    if (out->debugen) { out->enabled = 0; out->reason = 2; }
    else if (out->enabled && !out->mon_en) { out->enabled = 0; out->reason = 7; }
    if (clear) { st7789_trace.ring.count = st7789_trace.ring.next = 0; }
    __set_PRIMASK(mask);
}
#endif
