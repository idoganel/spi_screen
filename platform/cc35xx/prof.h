#ifndef CC35_PROF_H
#define CC35_PROF_H

#include <stdint.h>

int prof_init(void);
/* Task context, interrupts enabled, task kept runnable throughout a measurement.
 * Resolution is one core cycle (6.25 ns at 160 MHz); modulo-2^32 timestamps
 * wrap every 26.8435456 s. Accumulate deltas more often for longer transfers. */
uint32_t prof_cycles(void);
/* Always SysTick, including when authenticated debug makes DWT available. */
uint32_t prof_systick_cycles(void);
/* Wire IDs: 0 unavailable, 1 DWT, 2 SysTick. */
uint32_t prof_source(void);
uint32_t prof_cycles_to_us(uint32_t delta);
uint32_t prof_hz(void);
/* Interrupt-safe RTC time in 8 us units, extended under a short IRQ mask.
 * Sample at least once per 9.54 h (scheduler switches and SYS service do so). */
uint64_t prof_runtime_ticks(void);

#endif
