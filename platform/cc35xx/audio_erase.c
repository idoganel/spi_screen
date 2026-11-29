#include "audio_erase.h"
#include <FreeRTOS.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(driverlib/i2s.h)
#include DeviceFamily_constructPath(inc/hw_ints.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_rtc.h)

#define AUDIO_ERASE_RAM __attribute__((section(".internalRAM.bss.audio_erase"), aligned(32)))
#define AUDIO_ERASE_NOW() HWREG(RTC_BASE + RTC_O_TIME1U)
#define AUDIO_ERASE_IRQn ((IRQn_Type)(INT_I2S_IRQ_REQ - 16))
_Static_assert(configMAX_SYSCALL_INTERRUPT_PRIORITY == 0x10 && __NVIC_PRIO_BITS == 4,
               "recheck which priorities can run during an erase");
_Static_assert(CC35_ERASE_AUDIO_MS > 0 && CC35_ERASE_AUDIO_MS <= 250,
               "CC35_ERASE_AUDIO_MS must be an integer from 1 to 250");

int16_t audio_erase_pcm[AUDIO_ERASE_RESERVE_BLOCKS][AUDIO_ERASE_DMA_FRAMES * 2U] AUDIO_ERASE_RAM;
volatile struct audio_erase_state audio_erase_state AUDIO_ERASE_RAM;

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

static int audio_erase_irq_isolated(void)
{
    const uintptr_t vtor = SCB->VTOR;
    if (__get_BASEPRI() != configMAX_SYSCALL_INTERRUPT_PRIORITY ||
        NVIC_GetPriorityGrouping() > 3 || vtor >= 0x8000U ||
        ((void (**)(void))vtor)[INT_I2S_IRQ_REQ] != audio_erase_irq ||
        !NVIC_GetEnableIRQ(AUDIO_ERASE_IRQn) || !NVIC_GetPriority(AUDIO_ERASE_IRQn) ||
        !NVIC_GetPriority(PendSV_IRQn) || !NVIC_GetPriority(SysTick_IRQn)) {
        return 0;
    }
    for (int i = 0; i < NUM_INTERRUPTS - 16; ++i) {
        IRQn_Type irq = (IRQn_Type)i;
        if (irq != AUDIO_ERASE_IRQn && NVIC_GetEnableIRQ(irq) && !NVIC_GetPriority(irq)) {
            return 0;
        }
    }
    return 1;
}

FlashStigStatus audio_erase_sector(uint32_t address, uint8_t device)
{
    if (!audio_erase_state.running || audio_erase_state.fault) {
        return FlashSectorErase(address, device);
    }
    /* XMEM owns BASEPRI and its write mutex. Raise only our RAM vector, and
     * restore its regular priority before XMEM drops that mask. */
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if (primask || !audio_erase_irq_isolated()) {
        ++audio_erase_state.gap.skipped;
        __set_PRIMASK(primask);
        return FlashSectorErase(address, device);
    }
    uint32_t priority = NVIC_GetPriority(AUDIO_ERASE_IRQn);
    audio_erase_gap_begin(&audio_erase_state.gap, AUDIO_ERASE_NOW());
    NVIC_SetPriority(AUDIO_ERASE_IRQn, 0);
    __DSB();
    __ISB();
    __enable_irq();
    FlashStigStatus status = FlashSectorErase(address, device);
    __disable_irq();
    NVIC_SetPriority(AUDIO_ERASE_IRQn, priority);
    __DSB();
    __ISB();
    audio_erase_gap_end(&audio_erase_state.gap, AUDIO_ERASE_NOW());
    __enable_irq();
    return status;
}
