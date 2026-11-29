#include "audio_erase.h"
#include <FreeRTOS.h>
#include <task.h>
#include <stdbool.h>
#include <stdio.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(driverlib/i2s.h)
#include DeviceFamily_constructPath(inc/hw_ints.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_rtc.h)

#define AUDIO_ERASE_RAM __attribute__((section(".internalRAM.bss.audio_erase"), aligned(32)))
#define AUDIO_ERASE_NOW() HWREG(RTC_BASE + RTC_O_TIME1U)
#define AUDIO_ERASE_IRQn ((IRQn_Type)(INT_I2S_IRQ_REQ - 16))
#define AUDIO_ERASE_RTC_IRQn ((IRQn_Type)(INT_RTC_EVENT_IRQ - 16))
#define AUDIO_ERASE_MASKED_PRIORITY (configMAX_SYSCALL_INTERRUPT_PRIORITY >> (8U - __NVIC_PRIO_BITS))
#define AUDIO_ERASE_CRAM_END 0x8000U
#define AUDIO_ERASE_VTOR_ALIGN 512U
_Static_assert(configMAX_SYSCALL_INTERRUPT_PRIORITY == 0x10 && __NVIC_PRIO_BITS == 4,
               "recheck which priorities can run during an erase");
_Static_assert(CC35_ERASE_AUDIO_MS > 0 && CC35_ERASE_AUDIO_MS <= 250,
               "CC35_ERASE_AUDIO_MS must be an integer from 1 to 250");

int16_t audio_erase_pcm[AUDIO_ERASE_RESERVE_BLOCKS][AUDIO_ERASE_DMA_FRAMES * 2U] AUDIO_ERASE_RAM;
volatile struct audio_erase_state audio_erase_state AUDIO_ERASE_RAM;

enum {
    AUDIO_ERASE_SKIP_PRIMASK = 1U << 0,
    AUDIO_ERASE_SKIP_BASEPRI = 1U << 1,
    AUDIO_ERASE_SKIP_PRIGROUP = 1U << 2,
    AUDIO_ERASE_SKIP_VTOR = 1U << 3,
    AUDIO_ERASE_SKIP_VECTOR = 1U << 4,
    AUDIO_ERASE_SKIP_I2S_DISABLED = 1U << 5,
    AUDIO_ERASE_SKIP_I2S_PRIO = 1U << 6,
    AUDIO_ERASE_SKIP_PENDSV = 1U << 7,
    AUDIO_ERASE_SKIP_SYSTICK = 1U << 8,
    AUDIO_ERASE_SKIP_OTHER_IRQ = 1U << 9,
    AUDIO_ERASE_SKIP_DEBUGMON = 1U << 10,
};
/* Task-side only. Retain the last failing value for each reported reason. */
static audio_erase_skip_t audio_erase_skip;

/* This vector has no calls, including on fault. The audio task owns all recovery
 * and source reads, and reconciles the ISR's flags after XIP is available. */
__attribute__((section(".TI.ramfunc"), noinline))
void audio_erase_irq(void)
{
    uint32_t flags = HWREG(I2S_BASE + I2S_O_IRQFLAGS) & HWREG(I2S_BASE + I2S_O_IRQMASK);
    if (!flags) { return; }
    if (!audio_erase_state.running) {
        HWREG(I2S_BASE + I2S_O_IRQMASK) = 0;
        HWREG(I2S_BASE + I2S_O_IRQCLR) = flags;
        return;
    }
    if (audio_erase_state.gap.active) {
        audio_erase_gap_sample(&audio_erase_state.gap, AUDIO_ERASE_NOW());
        ++audio_erase_state.gap.services;
    }
    uint32_t error = flags & (I2S_INT_TIMEOUT | I2S_INT_BUS_ERR | I2S_INT_WCLK_ERR);
    if (flags & I2S_INT_DMA_OUT) {
        error |= flags & I2S_INT_PTR_ERR;
        if (!error) {
            uint32_t slot = audio_erase_ring_complete(&audio_erase_state.ring, AUDIO_ERASE_RESERVE_BLOCKS);
            if (slot < AUDIO_ERASE_RESERVE_BLOCKS) {
                /* The NEXT write acknowledges DMA_OUT. */
                HWREG(I2S_BASE + I2S_O_AIFOPTNXT) = (uintptr_t)audio_erase_pcm[slot];
                return;
            }
        }
    } else if (!error) {
        HWREG(I2S_BASE + I2S_O_IRQCLR) = flags;
        return;
    }
    audio_erase_state.i2s_error = error;
    audio_erase_state.fault = 1;
    HWREG(I2S_BASE + I2S_O_IRQMASK) = 0;
    HWREG(I2S_BASE + I2S_O_IRQCLR) = flags;
}

static uint32_t audio_erase_skip_reasons(uint32_t primask, uint32_t priority)
{
    uint32_t reasons = primask ? AUDIO_ERASE_SKIP_PRIMASK : 0;
    const uint32_t basepri = __get_BASEPRI();
    const uint32_t prigroup = NVIC_GetPriorityGrouping();
    const uintptr_t vtor = SCB->VTOR;
    if (basepri != configMAX_SYSCALL_INTERRUPT_PRIORITY) {
        audio_erase_skip.basepri = basepri;
        reasons |= AUDIO_ERASE_SKIP_BASEPRI;
    }
    /* All four implemented priority bits must be preemption bits. */
    if (prigroup > 7U - __NVIC_PRIO_BITS) {
        audio_erase_skip.prigroup = prigroup;
        reasons |= AUDIO_ERASE_SKIP_PRIGROUP;
    }
    if (vtor > AUDIO_ERASE_CRAM_END - NUM_INTERRUPTS * sizeof(uint32_t) ||
        vtor % AUDIO_ERASE_VTOR_ALIGN) {
        audio_erase_skip.vtor = vtor;
        reasons |= AUDIO_ERASE_SKIP_VTOR;
    } else {
        /* Read the exact entry (including the Thumb bit) from live CRAM. */
        uint32_t vector = HWREG(vtor + INT_I2S_IRQ_REQ * sizeof(uint32_t));
        if (vector != (uintptr_t)audio_erase_irq) {
            audio_erase_skip.vector = vector;
            reasons |= AUDIO_ERASE_SKIP_VECTOR;
        }
    }
    if (!NVIC_GetEnableIRQ(AUDIO_ERASE_IRQn)) { reasons |= AUDIO_ERASE_SKIP_I2S_DISABLED; }
    if (!priority) { reasons |= AUDIO_ERASE_SKIP_I2S_PRIO; }
    if (!NVIC_GetPriority(PendSV_IRQn)) { reasons |= AUDIO_ERASE_SKIP_PENDSV; }
    if (!NVIC_GetPriority(SysTick_IRQn)) { reasons |= AUDIO_ERASE_SKIP_SYSTICK; }
    if ((DCB->DEMCR & DCB_DEMCR_MON_EN_Msk) && !NVIC_GetPriority(DebugMonitor_IRQn)) {
        reasons |= AUDIO_ERASE_SKIP_DEBUGMON;
    }
    for (int i = 0; i < NUM_INTERRUPTS - 16; ++i) {
        IRQn_Type irq = (IRQn_Type)i;
        if (irq != AUDIO_ERASE_IRQn && NVIC_GetEnableIRQ(irq) && !NVIC_GetPriority(irq)) {
            audio_erase_skip.irq = i;
            reasons |= AUDIO_ERASE_SKIP_OTHER_IRQ;
            break;
        }
    }
    return reasons;
}

FlashStigStatus audio_erase_sector(uint32_t address, uint8_t device)
{
    /* XMEM owns BASEPRI and the write mutex. Keep PRIMASK set while changing
     * priorities so neither IRQ can run between the writes. */
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const uint32_t priority = NVIC_GetPriority(AUDIO_ERASE_IRQn);
    const bool playing = audio_erase_state.running && !audio_erase_state.fault;
    const uint32_t rtc_priority = NVIC_GetPriority(AUDIO_ERASE_RTC_IRQn);
    const bool mask_rtc = playing && !rtc_priority && NVIC_GetEnableIRQ(AUDIO_ERASE_RTC_IRQn);
    if (mask_rtc) {
        /* Power uses this IRQ to wake from idle. Defer it without clearing
         * pending state and let the isolation scan check the live priority. */
        NVIC_SetPriority(AUDIO_ERASE_RTC_IRQn, AUDIO_ERASE_MASKED_PRIORITY);
    }
    const uint32_t reasons = playing ? audio_erase_skip_reasons(primask, priority) : 0;
    const bool isolated = playing && !reasons;
    if (reasons) {
        audio_erase_skip.mask |= reasons;
        ++audio_erase_state.gap.skipped;
    }
    if (isolated) {
        audio_erase_gap_begin(&audio_erase_state.gap, AUDIO_ERASE_NOW());
        NVIC_SetPriority(AUDIO_ERASE_IRQn, 0);
        __DSB();
        __ISB();
        __enable_irq();
    }
    /* The fallback keeps PRIMASK set because BASEPRI alone cannot protect XIP. */
    FlashStigStatus status = FlashSectorErase(address, device);
    if (isolated) {
        __disable_irq();
        NVIC_SetPriority(AUDIO_ERASE_IRQn, priority);
        audio_erase_gap_end(&audio_erase_state.gap, AUDIO_ERASE_NOW());
    }
    if (mask_rtc) {
        NVIC_SetPriority(AUDIO_ERASE_RTC_IRQn, rtc_priority);
    }
    __DSB();
    __ISB();
    __set_PRIMASK(primask);
    return status;
}

void audio_erase_status(audio_erase_status_t *status)
{
    taskENTER_CRITICAL();
    status->gap = audio_erase_state.gap;
    status->skip = audio_erase_skip;
    taskEXIT_CRITICAL();
}

void audio_erase_reset_status(void)
{
    taskENTER_CRITICAL();
    audio_erase_state.gap = (audio_erase_gap_t){0};
    audio_erase_skip = (audio_erase_skip_t){0};
    taskEXIT_CRITICAL();
}

int audio_erase_format_status(char *out, size_t size, const audio_erase_status_t *status)
{
    const audio_erase_gap_t *gap = &status->gap;
    const audio_erase_skip_t *skip = &status->skip;
    int n = snprintf(out, size,
        " erase_irq_max_gap_us=%lu erase_irq_windows=%lu erase_irq_services=%lu erase_irq_skipped=%lu"
        " erase_skip_mask=0x%03lx erase_skip_basepri=0x%02lx erase_skip_prigroup=%lu"
        " erase_skip_vtor=0x%08lx erase_skip_i2s_vector=0x%08lx erase_skip_irq=%d",
        (unsigned long)gap->max_us, (unsigned long)gap->windows,
        (unsigned long)gap->services, (unsigned long)gap->skipped,
        (unsigned long)skip->mask, (unsigned long)skip->basepri, (unsigned long)skip->prigroup,
        (unsigned long)skip->vtor, (unsigned long)skip->vector,
        (skip->mask & AUDIO_ERASE_SKIP_OTHER_IRQ) ? skip->irq : -1);
    return n > 0 && (size_t)n < size ? n : 0;
}
