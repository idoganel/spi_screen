#ifndef AUDIO_DEVICE_STUB_H
#define AUDIO_DEVICE_STUB_H
#include <stdint.h>
#define I2S_BASE 0x40000000U
#define I2S_INT_ALL 0x3fU
void I2SDisableInt(uint32_t base, uint32_t bits);
uint32_t I2SGetOutPointerNext(uint32_t base);
uint32_t I2SGetOutPointer(uint32_t base);
uint32_t I2SGetInPointerNext(uint32_t base);
uint32_t I2SGetInPointer(uint32_t base);
void I2SSetOutPointer(uint32_t base, uint32_t pointer);
#endif
