#ifndef AUDIO_ERASE_CORE_H
#define AUDIO_ERASE_CORE_H

#include <stdint.h>

#define AUDIO_ERASE_DMA_FRAMES 256U
#define AUDIO_ERASE_MAX_RATE 44100U
/* Allow one partly played block, one next re-arm and one completion before refill. */
#define AUDIO_ERASE_BLOCK_MS_SCALE (AUDIO_ERASE_DMA_FRAMES * 1000U)
#define AUDIO_ERASE_BLOCKS(ms) \
    ((AUDIO_ERASE_MAX_RATE * (ms) + AUDIO_ERASE_BLOCK_MS_SCALE - 1U) / AUDIO_ERASE_BLOCK_MS_SCALE + 3U)

typedef struct {
    uint32_t produced, armed, completed, min_ring;
} audio_erase_ring_t;

typedef struct {
    uint32_t active, last_us, max_us, windows, services, skipped;
} audio_erase_gap_t;

/* Keep these inlined in the RAM interrupt. Positions reset on each prime. */
static inline audio_erase_ring_t audio_erase_ring_prime(uint32_t blocks)
{
    return (audio_erase_ring_t){blocks, 2, 0, blocks};
}

static inline uint32_t audio_erase_ring_complete(volatile audio_erase_ring_t *ring, uint32_t blocks)
{
    ++ring->completed;
    uint32_t fill = ring->produced - ring->completed;
    if (fill < ring->min_ring) { ring->min_ring = fill; }
    if (ring->armed == ring->produced) { return blocks; }
    return ring->armed++ % blocks;
}

static inline void audio_erase_gap_begin(volatile audio_erase_gap_t *gap, uint32_t now)
{
    gap->last_us = now;
    gap->active = 1;
    ++gap->windows;
}

static inline void audio_erase_gap_sample(volatile audio_erase_gap_t *gap, uint32_t now)
{
    uint32_t elapsed = now - gap->last_us;
    if (elapsed > gap->max_us) { gap->max_us = elapsed; }
    gap->last_us = now;
}

static inline void audio_erase_gap_end(volatile audio_erase_gap_t *gap, uint32_t now)
{
    audio_erase_gap_sample(gap, now);
    gap->active = 0;
}

#endif
