#include "encoder.h"

#include <ti/drivers/GPIO.h>
#include <ti/drivers/Power.h>
#include <ti/drivers/power/PowerWFF3.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(inc/hw_types.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_gptimer.h)

#define ENCODER_PIN_A 10
#define ENCODER_PIN_B 11
/* IOMUX GPIO10PCFG/GPIO11PCFG IOSEL 9 = gpt1_0 / gpt1_1 (hw_iomux.h). */
#define ENCODER_MUX_GPT1 9u
#define ENCODER_BASE GPTIMER1_BASE

static unsigned encoder_bits;

void encoder_init(void)
{
    /* The SDK GPTimerWFF3 driver has no QDEC mode, so program GPT1 directly
     * (TRM SWRU626 13.4.1). Power_setDependency gates on GPTIMER1 CLKCFG. */
    Power_setDependency(PowerWFF3_PERIPH_GPTIMER1);
    /* EC11 contacts short to GND; the internal pull-ups provide the high
     * level now that J15/J18 no longer connect the sensor I2C pull-ups. */
    (void)GPIO_setConfigAndMux(ENCODER_PIN_A, GPIO_CFG_INPUT | GPIO_CFG_IN_PU, ENCODER_MUX_GPT1);
    (void)GPIO_setConfigAndMux(ENCODER_PIN_B, GPIO_CFG_INPUT | GPIO_CFG_IN_PU, ENCODER_MUX_GPT1);

    HWREG(ENCODER_BASE + GPTIMER_O_CTL) = GPTIMER_CTL_MODE_DIS;
    uint32_t width = HWREG(ENCODER_BASE + GPTIMER_O_DESCEX) & GPTIMER_DESCEX_CNTRW_M;
    encoder_bits = width == GPTIMER_DESCEX_CNTRW_CNTR32 ? 32u :
                   width == GPTIMER_DESCEX_CNTRW_CNTR24 ? 24u : 16u;
    uint32_t top = encoder_bits == 32u ? UINT32_MAX : (UINT32_C(1) << encoder_bits) - 1u;
    HWREG(ENCODER_BASE + GPTIMER_O_IMASK) = 0;
    HWREG(ENCODER_BASE + GPTIMER_O_ICLR) = UINT32_MAX;
    HWREG(ENCODER_BASE + GPTIMER_O_C0CFG) = GPTIMER_C0CFG_INPUT;  /* PHA from IOC */
    HWREG(ENCODER_BASE + GPTIMER_O_C1CFG) = GPTIMER_C0CFG_INPUT;  /* PHB from IOC */
    HWREG(ENCODER_BASE + GPTIMER_O_C2CFG) = 0;                    /* no IDX */
    /* Sample at 80 MHz / 80 = 1 MHz. CHFILT requests 256 equal samples;
     * its effect in QDEC is unverified (reference chip-limit #14). */
    HWREG(ENCODER_BASE + GPTIMER_O_PRECFG) = (79u << GPTIMER_PRECFG_TICKDIV_S) | GPTIMER_PRECFG_TICKSRC_CLK;
    HWREG(ENCODER_BASE + GPTIMER_O_CHFILT) = (255u << GPTIMER_CHFILT_LOAD_S) | GPTIMER_CHFILT_MODE_TIMERCLK;
    /* Full-range target: the counter wraps modulo 2^width, which knob.c
     * unwraps. PTGT is only used with IDX, which is disabled. */
    HWREG(ENCODER_BASE + GPTIMER_O_TGT) = top;
    HWREG(ENCODER_BASE + GPTIMER_O_PTGT) = 0;
    HWREG(ENCODER_BASE + GPTIMER_O_CTL) = GPTIMER_CTL_MODE_QDEC;
}

uint32_t encoder_raw(void)
{
    return HWREG(ENCODER_BASE + GPTIMER_O_CNTR);
}

unsigned encoder_width(void)
{
    return encoder_bits;
}

int encoder_double_transition(void)
{
    return (HWREG(ENCODER_BASE + GPTIMER_O_QDECSTAT) & GPTIMER_QDECSTAT_DBLTRANS) != 0;
}
