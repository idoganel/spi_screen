#ifndef XFLASH_FAKE_H
#define XFLASH_FAKE_H
#include <stdbool.h>
#define CONFIG_GPIO_SPI_XFLASH_PICO 29
#define SPI_POL0_PHA1 9
#define __attribute__(x)
typedef unsigned StaticSemaphore_t;
typedef unsigned *SemaphoreHandle_t;
typedef struct { size_t count; void *txBuf, *rxBuf; int status; } SPI_Transaction;
typedef struct { unsigned baseAddr, txDmaChannel, rxDmaChannel; } SPIWFF3DMA_HWAttrs;
typedef struct { const void *hwAttrs; } SPI_Config;
typedef SPI_Config *SPI_Handle;
typedef struct { unsigned mode, transferMode, frameFormat, dataSize, bitRate, transferTimeout; } SPI_Params;
typedef struct { uint32_t lo; } ClockP_FreqHz;
enum { pdTRUE = 1, SPI_TRANSFER_COMPLETED = 0, SPI_TRANSFER_FAILED = 1, SPI_TRANSFER_CANCELED = 2,
    SPI_CONTROLLER = 3, SPI_MODE_BLOCKING, SPI_POL0_PHA0, CONFIG_SPI_XFLASH, CONFIG_GPIO_XFLASH_CS };
#define portMAX_DELAY UINT32_MAX
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)
#define SYSTIM_BASE 0x1000u
#define SYSTIM_O_TIME1U 0u
#define SPI_O_CLKCFG0 0u
#define SPI_O_CLKCFG1 4u
#define SPI_CLKCFG0_PRESC_M 255u
#define SPI_CLKCFG0_PRESC_S 0u
#define SPI_CLKCFG1_SCR_M 255u
#define SPI_CLKCFG1_SCR_S 0u
uint32_t *xflash_fake_register(uint32_t address);
#define HWREG(a) (*xflash_fake_register(a))
int xflash_fake_internal(const void *p, size_t n);
void GPIO_write(unsigned pin, unsigned value);
void ClockP_usleep(uint32_t us);
void ClockP_getCpuFreq(ClockP_FreqHz *f);
uint32_t ClockP_getSystemTickPeriod(void);
void vTaskDelay(unsigned ticks);
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *s);
int xSemaphoreTake(SemaphoreHandle_t s, uint32_t ticks);
int xSemaphoreGive(SemaphoreHandle_t s);
void SPI_Params_init(SPI_Params *p);
SPI_Handle SPI_open(unsigned index, const SPI_Params *p);
void SPI_close(SPI_Handle h);
bool SPI_transfer(SPI_Handle h, SPI_Transaction *t);
#endif
