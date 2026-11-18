#ifndef AUDIO_DEVICE_STUB_H
#define AUDIO_DEVICE_STUB_H
#include <stdint.h>
#include <stdbool.h>
#define I2S_BASE 0x40000000U
#define I2S_INT_ALL 0x3fU
#define I2S_O_CLKCFG 0U
#define I2S_O_AIFDMACFG 4U
#define I2S_O_STMPWCNT 8U
extern uint32_t test_registers[3];
#define HWREG(address) test_registers[((address) - I2S_BASE) / 4U]
uint32_t I2SIntStatus(uint32_t base, bool masked);
void I2SDisableInt(uint32_t base, uint32_t bits);
uint32_t I2SGetOutPointerNext(uint32_t base);
uint32_t I2SGetOutPointer(uint32_t base);
uint32_t I2SGetInPointerNext(uint32_t base);
uint32_t I2SGetInPointer(uint32_t base);
void I2SSetOutPointer(uint32_t base, uint32_t pointer);
#endif
