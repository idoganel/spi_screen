#ifndef SPI0_GUARD_H
#define SPI0_GUARD_H
#include <stdint.h>
#if CC35_XFLASH || CC35_LED_POC
/* Blocking task context only. Initializes lazily under a critical section. */
uint32_t spi0_guard_take(void);
void spi0_guard_give(void);
#else
static inline uint32_t spi0_guard_take(void) { return 0; }
static inline void spi0_guard_give(void) { }
#endif
#endif
