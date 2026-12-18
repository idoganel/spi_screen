#include "fan.h"
#include "prof.h"
#if CC35_LED
#include "led_strip.h"
#endif

#include <FreeRTOS.h>
#include <task.h>
#include <ti/drivers/GPIO.h>
#include <ti/drivers/Power.h>
#include <ti/drivers/dpl/ClockP.h>
#include <ti/drivers/dpl/TimestampP.h>
#include <ti/drivers/power/PowerWFF3.h>
#include <ti/devices/DeviceFamily.h>
#include DeviceFamily_constructPath(inc/hw_types.h)
#include DeviceFamily_constructPath(inc/hw_memmap.h)
#include DeviceFamily_constructPath(inc/hw_gptimer.h)

/* Pins and muxes from hw_iomux.h: GPIO18 selects gpt0_2 and GPIO10 selects gpt1_0,
 * both at IOSEL 9. GPIO18 is the only free VIO1 pin that reaches GPT0 (LCD RES was
 * moved to GPIO11 for this). GPIO10 reaches only GPT1. */
#define FAN_PWM_PIN 18
#define FAN_TACH_PIN 10
#define FAN_MUX_GPT 9u
#define FAN_PWM_BASE GPTIMER0_BASE
#define FAN_TACH_BASE GPTIMER1_BASE
#define FAN_PWM_TARGET_HZ 25000u
/* Tach counter clock after the prescaler. 1 MHz keeps a 16-bit counter good down to
 * 15 pulses/s, which is 450 RPM at 2 pulses per revolution. */
#define FAN_TACH_TICK_HZ 1000000u
/* Capture window: if no period completes within it, the fan is stopped or unplugged. */
#define FAN_TACH_TIMEOUT_MS 250u
/* RPM source (board, 2026-11-27): the GPT1 period capture never set RIS.C0CC although the
 * pad showed a clean tach square wave (low 53 %, edges tracking duty), so each falling edge
 * is timestamped in a GPIO interrupt instead. TimestampP runs at 125 kHz (8 us), the same
 * clock FAN CHECK and SYS use, so RPM no longer depends on the unverified GPT clock. At
 * 4,900 RPM that is about 160 interrupts per second. */
#define FAN_STAMP_HZ 125000u
/* Last 17 edge stamps = 16 intervals (8 revolutions at PPR 2), and at least 4 intervals
 * before reporting a speed. */
#define FAN_RING 17u
#define FAN_MIN_STAMPS 5u

static int fan_ready;
static uint8_t fan_duty;
static uint32_t fan_pwm_hz, fan_tach_hz, fan_pwm_period, fan_timeouts;
static uint32_t fan_capture_period, fan_capture_rpm, fan_extra_edges, fan_quiet_since;
static volatile uint32_t fan_stamps[FAN_RING];
static volatile uint32_t fan_stamp_head, fan_stamp_count;
static fan_metrics_t fan_window;

static void fan_tach_isr(uint_least8_t index)
{
    (void)index;
    fan_stamps[fan_stamp_head] = TimestampP_getNative32();
    fan_stamp_head = fan_stamp_head + 1u == FAN_RING ? 0u : fan_stamp_head + 1u;
    if (fan_stamp_count < FAN_RING) { ++fan_stamp_count; }
}

/* RPM from the stamp ring, robust to glitch edges. D9 matrix (2026-11-27): about one
 * 10 Hz sample in ten read ~10% high in every scenario, idle included, which the fan's
 * inertia rules out, so the line carries occasional extra falling edges. A glitch splits
 * one interval in two but leaves the total span unchanged. The median interval is barely
 * moved by it, so round(span / median) is the true interval count, and the RPM uses that
 * count over the exact span. An adaptive "reject edges sooner than 3/4 period" gate was
 * tried first and locked at 1/3 speed during spin-up: it rejected real edges and never
 * recovered. This method keeps no state between readings, so it cannot lock. */
static void fan_tach_compute(uint32_t count, uint32_t head)
{
    uint32_t sorted[FAN_RING - 1u];
    uint32_t first = (head + FAN_RING - count) % FAN_RING;
    uint32_t intervals = count - 1u;
    for (uint32_t i = 0; i < intervals; ++i) {
        uint32_t a = fan_stamps[(first + i) % FAN_RING], b = fan_stamps[(first + i + 1u) % FAN_RING];
        uint32_t d = b - a, j = i;
        while (j > 0u && sorted[j - 1u] > d) { sorted[j] = sorted[j - 1u]; --j; }
        sorted[j] = d;
    }
    uint32_t span = fan_stamps[(head + FAN_RING - 1u) % FAN_RING] - fan_stamps[first];
    /* Even count: the middle pair averages the two poles' slightly different intervals. */
    uint32_t median = intervals & 1u ? sorted[intervals / 2u]
                                     : (sorted[intervals / 2u - 1u] + sorted[intervals / 2u]) / 2u;
    if (!median || !span) { return; }
    uint32_t n = (span + median / 2u) / median;
    if (n == 0u) { n = 1u; }
    fan_capture_period = span / n;
    fan_capture_rpm = (uint32_t)((uint64_t)n * FAN_STAMP_HZ * 60u / ((uint64_t)span * FAN_TACH_PPR));
    fan_extra_edges = intervals > n ? intervals - n : 0u;
}

/* The GPT counter clock is half the CPU clock (SDK PWMTimerWFF3.c, GPTimerWFF3.h: 40 MHz).
 * UNVERIFIED on the bench: PRECFG says its tick source is "the system clock" and the old
 * encoder.c assumed 80 MHz. If the measured PWM frequency or RPM is off by exactly 2x, this
 * is why. First board check: compare the reported pwm_hz against a scope or counter on
 * GPIO18, and the tach period against a signal of known frequency. */
static uint32_t fan_gpt_clock(void)
{
    ClockP_FreqHz freq;
    ClockP_getCpuFreq(&freq);
    return freq.lo / 2u;
}

static void fan_pwm_start(void)
{
    uint32_t clock = fan_gpt_clock();
    /* Edge-aligned PWM: UP_PER counts 0..TGT, output set at 0 and cleared on compare,
     * so duty = CC / (TGT + 1) (hw_gptimer.h, C0CFG CCACT SET_ON_0_TGL_ON_CMP). */
    fan_pwm_period = clock / FAN_PWM_TARGET_HZ;
    fan_pwm_hz = clock / fan_pwm_period;
    Power_setDependency(PowerWFF3_PERIPH_GPTIMER0);
    /* Keep the CPU out of SLEEP while the timer runs: its registers do not survive it
     * (Power.md, "Peripheral state not retained across SLEEP"). */
    Power_setConstraint(PowerWFF3_DISALLOW_SLEEP);
    HWREG(FAN_PWM_BASE + GPTIMER_O_CTL) = GPTIMER_CTL_MODE_DIS;
    HWREG(FAN_PWM_BASE + GPTIMER_O_IMASK) = 0;
    HWREG(FAN_PWM_BASE + GPTIMER_O_ICLR) = UINT32_MAX;
    HWREG(FAN_PWM_BASE + GPTIMER_O_PRECFG) = 0;
    HWREG(FAN_PWM_BASE + GPTIMER_O_CNTR) = 0;
    HWREG(FAN_PWM_BASE + GPTIMER_O_TGT) = fan_pwm_period - 1u;
    HWREG(FAN_PWM_BASE + GPTIMER_O_C2CC) = 0;
    /* OUT2 enable is bit 10, as GPTimerWFF3_configureChannels does for channel 2. */
    HWREG(FAN_PWM_BASE + GPTIMER_O_C2CFG) = GPTIMER_C2CFG_CCACT_SET_ON_0_TGL_ON_CMP | GPTIMER_C0CFG_OUT2_EN;
    (void)GPIO_setConfigAndMux(FAN_PWM_PIN, GPIO_CFG_NO_DIR, FAN_MUX_GPT);
    HWREG(FAN_PWM_BASE + GPTIMER_O_CTL) = GPTIMER_CTL_MODE_UP_PER;
}

static void fan_tach_start(void)
{
    uint32_t clock = fan_gpt_clock();
    uint32_t divider = clock / FAN_TACH_TICK_HZ;
    if (divider < 1u) { divider = 1u; }
    fan_tach_hz = clock / divider;
    Power_setDependency(PowerWFF3_PERIPH_GPTIMER1);
    HWREG(FAN_TACH_BASE + GPTIMER_O_CTL) = GPTIMER_CTL_MODE_DIS;
    HWREG(FAN_TACH_BASE + GPTIMER_O_IMASK) = 0;
    HWREG(FAN_TACH_BASE + GPTIMER_O_ICLR) = UINT32_MAX;
    /* TICKDIV is divider - 1 (encoder.c used 79 for /80). */
    HWREG(FAN_TACH_BASE + GPTIMER_O_PRECFG) = ((divider - 1u) << GPTIMER_PRECFG_TICKDIV_S) | GPTIMER_PRECFG_TICKSRC_CLK;
    HWREG(FAN_TACH_BASE + GPTIMER_O_CNTR) = 0;
    /* The counter counts to TGT then times the measurement out (hw_gptimer.h, PER_PULSE_WIDTH_MEAS). */
    uint32_t width = HWREG(FAN_TACH_BASE + GPTIMER_O_DESCEX) & GPTIMER_DESCEX_CNTRW_M;
    uint32_t top = width == GPTIMER_DESCEX_CNTRW_CNTR32 ? UINT32_MAX :
                   width == GPTIMER_DESCEX_CNTRW_CNTR24 ? 0xFFFFFFu : 0xFFFFu;
    uint32_t window = (fan_tach_hz / 1000u) * FAN_TACH_TIMEOUT_MS;
    HWREG(FAN_TACH_BASE + GPTIMER_O_TGT) = window < top ? window : top;
    /* Channel 0, falling edge, input from the IO controller. hw_gptimer.h: configure INPUT and
     * CCACT while CTL.MODE is DIS, then start the timer. Edge-detection flushes on DIS -> run,
     * so the edge can be set up front without capturing a stale sample. */
    /* GPT1 stays configured only so FAN DIAG can still show its registers; the pad is a
     * GPIO with a falling-edge interrupt (see FAN_STAMP_HZ). */
    GPIO_setCallback(FAN_TACH_PIN, fan_tach_isr);
    (void)GPIO_setConfigAndMux(FAN_TACH_PIN, GPIO_CFG_INPUT | GPIO_CFG_IN_NOPULL | GPIO_CFG_IN_INT_FALLING |
                               GPIO_CFG_INT_ENABLE, GPIO_MUX_GPIO);
    /* OUT0_EN as the SDK driver sets for every active channel (GPTimerWFF3_configureChannels:
     * `regVal |= GPTIMER_C0CFG_OUT0_EN << i`). The header says the capture "sets enabled outputs
     * and RIS.C0CC", so the flag may depend on it. Found by comparing with the SDK, unverified. */
    HWREG(FAN_TACH_BASE + GPTIMER_O_C0CFG) = GPTIMER_C0CFG_CCACT_PER_PULSE_WIDTH_MEAS | GPTIMER_C0CFG_INPUT_IO |
                                             GPTIMER_C0CFG_EDGE_FALL | GPTIMER_C0CFG_OUT0_EN;
    HWREG(FAN_TACH_BASE + GPTIMER_O_CTL) = GPTIMER_CTL_MODE_UP_PER;
}

#if CC35_FAN_DIAG
static int fan_pullup_on;

int fan_tach_pullup(int on)
{
    if (!fan_ready) { return -1; }
    fan_pullup_on = on ? 1 : 0;
    /* Reconfigure with the new pull and keep the edge interrupt enabled. */
    return GPIO_setConfigAndMux(FAN_TACH_PIN, GPIO_CFG_INPUT | (on ? GPIO_CFG_IN_PU : GPIO_CFG_IN_NOPULL) |
                                GPIO_CFG_IN_INT_FALLING | GPIO_CFG_INT_ENABLE, GPIO_MUX_GPIO) < 0 ? -1 : 0;
}

void fan_diag(fan_diag_t *out)
{
    /* Sample the pad for 200 ms of RTOS time: a 2-pulse/rev tach at 1000 RPM is about
     * 33 Hz (30 ms period), so this window holds several edges if any signal exists. A
     * fixed count of back-to-back reads would finish in a few ms and miss them. */
    uint32_t last = (uint32_t)GPIO_read(FAN_TACH_PIN), low = last == 0u, edges = 0;
    TickType_t begin = xTaskGetTickCount();
    out->samples = 1;
    while ((TickType_t)(xTaskGetTickCount() - begin) < pdMS_TO_TICKS(200)) {
        for (unsigned i = 0; i < 256; ++i) {
            uint32_t level = (uint32_t)GPIO_read(FAN_TACH_PIN);
            low += level == 0u;
            edges += level != last;
            last = level;
            ++out->samples;
        }
    }
    out->pad_level = last;
    out->pad_low = low;
    out->pad_edges = edges;
    out->cntr = HWREG(FAN_TACH_BASE + GPTIMER_O_CNTR);
    out->ris = HWREG(FAN_TACH_BASE + GPTIMER_O_RIS);
    out->ctl = HWREG(FAN_TACH_BASE + GPTIMER_O_CTL);
    out->c0cfg = HWREG(FAN_TACH_BASE + GPTIMER_O_C0CFG);
    out->pullup = (uint32_t)fan_pullup_on;
    out->c0cc = HWREG(FAN_TACH_BASE + GPTIMER_O_C0CC);
    out->pc0cc = HWREG(FAN_TACH_BASE + GPTIMER_O_PC0CC);
    out->tgt = HWREG(FAN_TACH_BASE + GPTIMER_O_TGT);
    out->precfg = HWREG(FAN_TACH_BASE + GPTIMER_O_PRECFG);
}
#endif

int fan_init(void)
{
    if (fan_ready) { return 0; }
    fan_pwm_start();
    fan_tach_start();
    fan_duty = 0;
#if CC35_LED
    led_strip_fan(fan_duty);
#endif
    fan_ready = 1;
    return 0;
}

int fan_set_duty(unsigned duty_pct)
{
    if (!fan_ready || duty_pct > 100u) { return -1; }
    /* CC > TGT gives a constant high, CC = 0 gives a constant low (hw_gptimer.h). */
    uint32_t compare = duty_pct >= 100u ? fan_pwm_period : (fan_pwm_period * duty_pct) / 100u;
    taskENTER_CRITICAL();
    HWREG(FAN_PWM_BASE + GPTIMER_O_C2CC) = compare;
    fan_duty = (uint8_t)duty_pct;
    fan_metrics_duty(&fan_window, duty_pct);
#if CC35_LED
    /* Keep console and UI updates in PWM order. This only nests the
     * task critical section to store the latest duty, even before LED start. */
    led_strip_fan(duty_pct);
#endif
    taskEXIT_CRITICAL();
    return 0;
}

static void fan_status_locked(fan_status_t *out)
{
    if (fan_ready) {
        /* Callers hold a critical section, so the ring and its indices are consistent. */
        uint32_t now = TimestampP_getNative32();
        uint32_t count = fan_stamp_count, head = fan_stamp_head;
        const uint32_t timeout = FAN_STAMP_HZ / 1000u * FAN_TACH_TIMEOUT_MS;
        if (count && now - fan_stamps[(head + FAN_RING - 1u) % FAN_RING] >= timeout) {
            /* No edge for a whole window: stopped or unplugged. Drop the stale stamps so
             * the next spin-up is not averaged with them. */
            fan_stamp_count = count = 0;
            fan_capture_period = fan_capture_rpm = fan_extra_edges = 0;
            ++fan_timeouts;
            fan_quiet_since = now;
        } else if (!count && now - fan_quiet_since >= timeout) {
            ++fan_timeouts;
            fan_quiet_since = now;
        }
        if (count >= FAN_MIN_STAMPS) { fan_tach_compute(count, head); }
    }
    *out = (fan_status_t){.duty_pct = fan_duty, .pwm_hz = fan_pwm_hz, .tick_hz = FAN_STAMP_HZ,
                          .period_ticks = fan_capture_period, .pulse_ticks = 0u,
                          .rpm = fan_capture_rpm, .timeouts = fan_timeouts, .glitches = fan_extra_edges};
}

void fan_status(fan_status_t *out)
{
    taskENTER_CRITICAL();
    fan_status_locked(out);
    taskEXIT_CRITICAL();
}

void fan_stats_sample(void)
{
    fan_status_t status;
    taskENTER_CRITICAL();
    fan_status_locked(&status);
    fan_metrics_sample(&fan_window, status.rpm, status.timeouts);
    taskEXIT_CRITICAL();
}

void fan_stats_reset(void)
{
    fan_status_t status;
    taskENTER_CRITICAL();
    fan_status_locked(&status);
    fan_metrics_reset(&fan_window, status.duty_pct, status.timeouts);
    fan_window.rpm_last = status.rpm;
    taskEXIT_CRITICAL();
}

void fan_stats_snapshot(fan_metrics_t *out)
{
    taskENTER_CRITICAL();
    *out = fan_window;
    taskEXIT_CRITICAL();
}

void fan_stream_status(uint32_t *rpm, uint32_t *duty)
{
    taskENTER_CRITICAL();
    *rpm = fan_window.rpm_last;
    *duty = fan_duty;
    taskEXIT_CRITICAL();
}

int fan_check(unsigned ms, fan_check_t *out)
{
    if (!fan_ready) { return -1; }
    const uint32_t target = ms * 125u;
    uint32_t start = (uint32_t)prof_runtime_ticks(), elapsed;
    uint32_t last = GPIO_read(FAN_TACH_PIN), edges = 0;
    /* Count falling edges only, as GPT1 does. Poll in the console task with
     * interrupts enabled; a scheduling gap can miss an edge under load. */
    do {
        for (unsigned i = 0; i < 128; ++i) {
            uint32_t level = GPIO_read(FAN_TACH_PIN);
            edges += last != 0u && level == 0u;
            last = level;
        }
        elapsed = (uint32_t)prof_runtime_ticks() - start;
    } while (elapsed < target);
    fan_status_t status;
    fan_status(&status);
    *out = (fan_check_t){.ms = elapsed / 125u, .edges = edges,
                         .pad_rpm = (uint32_t)((uint64_t)edges * 7500000u / ((uint64_t)elapsed * FAN_TACH_PPR)),
                         .capture_rpm = status.rpm, .pwm_hz = status.pwm_hz, .gpt_hz = fan_gpt_clock()};
    return 0;
}
