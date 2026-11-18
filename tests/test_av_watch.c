#include "asset_av.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
/* The watchdog/scheduler has no payload dependency. Fail if this test ever
 * strays into band reconstruction instead of silently faking a valid pack. */
asset_error_t asset_entry_block(const asset_entry_t *entry, uint32_t frame, uint32_t band, asset_block_t *block)
{
    (void)entry; (void)frame; (void)band; (void)block;
    CHECK(0); return ASSET_ERR_ARGUMENT;
}
int main(void)
{
    asset_av_watch_t w;
    asset_av_t a;
    asset_av_begin(&a, 22050, 30, 1);
    asset_av_watch_begin(&w, 0, 5000);
    /* Board signature: estimated position oscillates on every recovery,
     * due never arrives, and confirmed DMA completions freeze. */
    for (uint32_t ms = 0; ms < 5000; ++ms) {
        uint32_t position = ms & 1U ? 256U : 0U;
        CHECK(asset_av_due(&a, 1, 150, position) == -1);
        CHECK(!asset_av_watch_check(&w, ms, 0, 0));
    }
    CHECK(asset_av_watch_check(&w, 5000, 0, 0) == -2);
    asset_av_watch_begin(&w, 0, 5000);
    CHECK(!asset_av_watch_check(&w, 4999, 256, 0));
    CHECK(!asset_av_watch_check(&w, 7999, 512, 0));
    CHECK(asset_av_watch_check(&w, 8000, 768, 0) == -4);
    asset_av_watch_begin(&w, UINT32_MAX - 100U, 5000);
    CHECK(!asset_av_watch_check(&w, 4898, 0, 0));
    CHECK(asset_av_watch_check(&w, 4899, 0, 0) == -2);
    asset_av_watch_begin(&w, 0, 5000);
    CHECK(!asset_av_watch_check(&w, 1, 256, 0));
    CHECK(!asset_av_watch_check(&w, 4999, 0, 0));
    CHECK(asset_av_watch_check(&w, 5001, 256, 0) == -2);
    CHECK(asset_av_watch_check(&w, 2, 256, 1) == -5);
    /* The audio tail uses the same deadline even for a sub-transaction clip. */
    asset_av_watch_begin(&w, 0, 1);
    CHECK(!asset_av_watch_check(&w, 3000, 0, 0));
    CHECK(asset_av_watch_check(&w, 3001, 0, 0) == -4);
    puts("A/V frozen completions, oscillating interpolation, total deadline, failure and wrap PASS");
    return 0;
}
