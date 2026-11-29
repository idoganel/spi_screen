#include "audio_erase_core.h"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    CHECK(AUDIO_ERASE_BLOCKS(60U) == 14U);
    for (uint32_t ms = 1; ms <= 250; ++ms) {
        uint32_t covered_frames = (AUDIO_ERASE_BLOCKS(ms) - 3U) * AUDIO_ERASE_DMA_FRAMES;
        CHECK(covered_frames * 1000U >= AUDIO_ERASE_MAX_RATE * ms);
        CHECK((covered_frames - AUDIO_ERASE_DMA_FRAMES) * 1000U < AUDIO_ERASE_MAX_RATE * ms);
    }

    const uint32_t blocks = AUDIO_ERASE_BLOCKS(60U);
    audio_erase_ring_t ring = audio_erase_ring_prime(blocks);
    CHECK(ring.produced == blocks && ring.armed == 2U && !ring.completed);
    /* No producer is available during this window. Every re-arm consumes a
     * different decoded buffer, and the hardware's current/next stay owned. */
    for (uint32_t i = 2; i < blocks; ++i) {
        CHECK(audio_erase_ring_complete(&ring, blocks) == i);
        CHECK(ring.armed - ring.completed == 2U);
    }
    CHECK(ring.min_ring == 2U && ring.completed == blocks - 2U);
    CHECK(audio_erase_ring_complete(&ring, blocks) == blocks);
    CHECK(ring.min_ring == 1U && ring.armed == blocks);

    ring = audio_erase_ring_prime(blocks);
    for (uint32_t i = 0; i < blocks * 3; ++i) {
        CHECK(audio_erase_ring_complete(&ring, blocks) == (i + 2U) % blocks);
        CHECK(ring.produced - ring.completed == blocks - 1U);
        CHECK(ring.produced % blocks == i % blocks);
        ++ring.produced;
    }
    CHECK(ring.min_ring == blocks - 1U);

    audio_erase_gap_t gap = {0};
    audio_erase_gap_begin(&gap, UINT32_MAX - 9U);
    CHECK(gap.active && gap.windows == 1U);
    audio_erase_gap_sample(&gap, 10U);
    CHECK(gap.max_us == 20U);
    audio_erase_gap_sample(&gap, 15U);
    audio_erase_gap_end(&gap, 50U);
    CHECK(!gap.active && gap.max_us == 35U);
    audio_erase_gap_begin(&gap, 1000U);
    audio_erase_gap_end(&gap, 1100U);
    CHECK(!gap.active && gap.windows == 2U && gap.max_us == 100U);
    return 0;
}
