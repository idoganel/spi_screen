#ifndef ST7789_FAKE_H
#define ST7789_FAKE_H
#include <stdbool.h>
#include <stdint.h>
#define __attribute__(x)
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned StaticSemaphore_t;
typedef unsigned *SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define portTICK_PERIOD_MS 1u
#define pdMS_TO_TICKS(ms) (ms)
#define portYIELD_FROM_ISR(wake) ((void)(wake))
typedef struct SPI_Transaction {
    size_t count;
    void *txBuf, *rxBuf;
    int status;
    struct SPI_Transaction *nextPtr;
} SPI_Transaction;
typedef struct {
    SPI_Transaction *headPtr, *tailPtr, *completedTransfers;
    size_t framesQueued, framesTransferred, transferSize;
    unsigned hwi;
} SPIWFF3DMA_Object;
typedef unsigned *HwiP_Handle;
typedef struct {
    uint32_t baseAddr;
    unsigned txDmaChannel, rxDmaChannel, intNum;
    unsigned sclkPin, sclkPinMux, picoPin, picoPinMux, pociPin, pociPinMux, csnPin, csnPinMux;
    unsigned txChannelEvtMux;
} SPIWFF3DMA_HWAttrs;
typedef struct { void *object; const void *hwAttrs; } SPI_Config;
typedef SPI_Config *SPI_Handle;
typedef struct {
    unsigned mode, transferMode, frameFormat, dataSize, bitRate;
    void (*transferCallbackFxn)(SPI_Handle, SPI_Transaction *);
} SPI_Params;
typedef struct { uint32_t lo; } ClockP_FreqHz;
enum { SPI_TRANSFER_COMPLETED = 0, SPI_TRANSFER_STARTED, SPI_TRANSFER_CANCELED,
    SPI_TRANSFER_FAILED, SPI_TRANSFER_CSN_DEASSERT, SPI_CONTROLLER,
    SPI_MODE_CALLBACK, SPI_POL0_PHA0, PowerWFF3_DISALLOW_SLEEP,
    GPIO_CFG_NO_DIR, GPIO_CFG_INPUT, CONFIG_LCD_DC, CONFIG_LCD_RES, CONFIG_SPI_LCD };
#define SPI1_BASE 0x41230000u
#define SYSTIM_BASE 0x411e2000u
#define SYSTIM_O_TIME1U 0x104u
#define HOST_DMA_TGT_BASE 0x41a00000u
#define DMA_CH_OFFSET 0x1000u
#define HOST_DMA_O_CH0STA 0x1000u
#define HOST_DMA_O_CH0TCTL2 0x1010u
#define HOST_DMA_O_CH0TSTA 0x1014u
#define HOST_DMA_O_CH0JCTL 0x101cu
#define HOST_DMA_CH0STA_RUN_M 0x10000u
#define HOST_DMA_CH0TSTA_STA_M 1u
#define DMA_CMD_ABORT 2u
#define DMA_CMD_INIT 4u
#define DMA_HW_EVT_EXC 4u
#define SPI_O_IMASK 0x44u
#define SPI_O_RIS 0x48u
#define SPI_O_MIS 0x4cu
#define SPI_O_ICLR 0x50u
#define SPI_O_CTL0 0x100u
#define SPI_O_CTL1 0x104u
#define SPI_O_CLKCFG0 0x108u
#define SPI_O_CLKCFG1 0x10cu
#define SPI_O_DMACR 0x114u
#define SPI_O_TXDATA 0x150u
#define SPI_O_RXDATA 0x140u
#define SPI_O_STA 0x160u
#define SPI_CTL1_EN_M 1u
#define SPI_CTL1_EN 1u
#define SPI_CTL0_HWCSN_ENABLE 0x400u
#define SPI_CTL0_DSS_M 0xfu
#define SPI_CTL0_FIFORST_RST_TRIG 0x800u
#define SPI_CTL0_FIFORST SPI_CTL0_FIFORST_RST_TRIG
#define SPI_DMACR_TXEN 0x100u
#define SPI_DMACR_RXEN 1u
#define SPI_STA_RFE 4u
#define SPI_STA_TFE 1u
#define SPI_STA_BUSY 0x10u
#define SPI_STA_TNF 2u
#define SPI_CLKCFG0_PRESC_M 0xffu
#define SPI_CLKCFG0_PRESC_S 0u
#define SPI_CLKCFG1_SCR_M 0xffu
#define SPI_CLKCFG1_SCR_S 0u
#define SPI_ICLR_RXOVF 1u
#define SPI_ICLR_PER 2u
#define SPI_ICLR_RTOUT 4u
#define SPI_ICLR_RX 8u
#define SPI_ICLR_TX 0x10u
#define SPI_ICLR_TXEMPTY 0x20u
#define SPI_ICLR_IDLE 0x40u
#define SPI_ICLR_DMARX 0x80u
#define SPI_ICLR_DMATX 0x100u
#define SPI_MIS_DMATX 0x100u
#define SPI_IMASK_DMATX 0x100u
uint32_t *test_register(uint32_t address);
#define HWREG(address) (*test_register(address))
uintptr_t HwiP_disable(void);
void HwiP_restore(uintptr_t key);
int HwiP_inISR(void);
void HwiP_clearInterrupt(unsigned interrupt);
void HwiP_setFunc(HwiP_Handle handle, void (*function)(uintptr_t), uintptr_t arg);
void DMAWFF3_connectChannel(uint32_t channel, unsigned event);
void DMAWFF3_clearInterrupt(uint32_t mask);
unsigned DMAWFF3_getRemainingBytes(uint32_t channel);
void DMAWFF3_startTransaction(uint32_t channel, const uint32_t *source, uint32_t *destination,
    uint16_t bytes, bool burst);
void Power_setConstraint(unsigned constraint);
void Power_releaseConstraint(unsigned constraint);
void DMAClearInt(uint32_t mask);
void GPIO_write(unsigned pin, unsigned value);
void GPIO_setConfigAndMux(unsigned pin, unsigned config, unsigned mux);
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *buffer);
int xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks);
int xSemaphoreGive(SemaphoreHandle_t semaphore);
void xSemaphoreGiveFromISR(SemaphoreHandle_t semaphore, BaseType_t *wake);
bool SPI_transfer(SPI_Handle handle, SPI_Transaction *transaction);
void SPI_init(void);
void SPI_close(SPI_Handle handle);
SPI_Handle SPI_open(unsigned index, const SPI_Params *params);
void SPI_Params_init(SPI_Params *params);
void ClockP_getCpuFreq(ClockP_FreqHz *frequency);
void wifi_hif_snapshot(wifi_hif_stats_t *stats);
#endif
