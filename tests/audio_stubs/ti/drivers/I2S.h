#ifndef AUDIO_I2S_STUB_H
#define AUDIO_I2S_STUB_H
#include <stdint.h>
#include <stddef.h>
#include "utils/List.h"
typedef struct {
    List_Elem queueElement;
    void *bufPtr;
    size_t bufSize;
    uintptr_t arg;
} I2S_Transaction;
typedef struct { int token; } I2S_Config;
typedef I2S_Config *I2S_Handle;
typedef void (*I2S_Callback)(I2S_Handle, int_fast16_t, I2S_Transaction *);
typedef struct {
    uint32_t samplingFrequency, fixedBufferLength, SD0Use, SD0Channels, SD1Use, SD1Channels, CCLKDivider;
    uint32_t afterWordPadding;
    I2S_Callback writeCallback, errorCallback;
} I2S_Params;
#define I2S_ALL_TRANSACTIONS_SUCCESS 1U
#define I2S_TRANSACTION_SUCCESS 2U
#define I2S_WS_ERROR 0x400U
#define I2S_SD0_DISABLED 0
#define I2S_SD1_OUTPUT 2
#define I2S_CHANNELS_NONE 0
#define I2S_CHANNELS_STEREO 3
void I2S_init(void);
void I2S_Params_init(I2S_Params *params);
I2S_Handle I2S_open(unsigned index, I2S_Params *params);
void I2S_close(I2S_Handle handle);
void I2S_stopWrite(I2S_Handle handle);
void I2S_stopClocks(I2S_Handle handle);
void I2S_startWrite(I2S_Handle handle);
void I2S_startClocks(I2S_Handle handle);
void I2S_setWriteQueueHead(I2S_Handle handle, I2S_Transaction *tx);
void I2S_Transaction_init(I2S_Transaction *tx);
#endif
