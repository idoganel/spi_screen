#ifndef CC35_AUDIO_ERASE_H
#define CC35_AUDIO_ERASE_H

void audio_i2s_sector_restored(void);

#if CC35_ERASE_AUDIO == 2
#include "audio_erase_core.h"
#include <stddef.h>
#include <ti/drivers/xmem/flash/FlashWFF3.h>

#define AUDIO_ERASE_RESERVE_BLOCKS AUDIO_ERASE_BLOCKS(CC35_ERASE_AUDIO_MS)

extern int16_t audio_erase_pcm[AUDIO_ERASE_RESERVE_BLOCKS][AUDIO_ERASE_DMA_FRAMES * 2U];
extern volatile struct audio_erase_state {
    audio_erase_ring_t ring;
    audio_erase_gap_t gap;
    uint32_t running, fault, i2s_error;
} audio_erase_state;

typedef struct {
    uint32_t mask, basepri, prigroup, vtor, vector;
    int irq;
} audio_erase_skip_t;

typedef struct {
    audio_erase_gap_t gap;
    audio_erase_skip_t skip;
} audio_erase_status_t;

void audio_erase_irq(void);
FlashStigStatus audio_erase_sector(uint32_t address, uint8_t device);
void audio_erase_status(audio_erase_status_t *status);
void audio_erase_reset_status(void);
int audio_erase_format_status(char *out, size_t size, const audio_erase_status_t *status);
#endif

#endif
