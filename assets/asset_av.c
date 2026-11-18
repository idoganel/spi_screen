#include "asset_av.h"
#include <string.h>
void asset_av_watch_begin(asset_av_watch_t *w, uint32_t now, uint32_t duration)
{
    w->start_ms = w->progress_ms = now;
    w->completed = 0;
    w->deadline_ms = duration + ASSET_AV_MARGIN_MS;
}
int asset_av_watch_check(asset_av_watch_t *w, uint32_t now, uint32_t completed, int failed)
{
    if (completed > w->completed) { w->completed = completed; w->progress_ms = now; }
    if (failed) { return -5; }
    if (now - w->start_ms >= w->deadline_ms) { return -4; }
    if (now - w->progress_ms >= ASSET_AV_STALL_MS) { return -2; }
    return 0;
}
void asset_av_begin(asset_av_t *a, uint32_t rate, uint32_t num, uint32_t den)
{
    memset(a, 0, sizeof(*a)); a->rate = rate; a->fps_num = num; a->fps_den = den;
}
uint32_t asset_av_sample(const asset_av_t *a, uint32_t frame)
{
    return (uint32_t)((uint64_t)frame * a->rate * a->fps_den / a->fps_num);
}
int32_t asset_av_due(asset_av_t *a, uint32_t next, uint32_t total, uint32_t samples)
{
    if (next >= total || samples < asset_av_sample(a, next)) { return -1; }
    /* Invert the floored deadline, including rational/non-integral rates. */
    uint32_t due = (uint32_t)((((uint64_t)samples + 1U) * a->fps_num - 1U) / ((uint64_t)a->rate * a->fps_den));
    if (due >= total) { due = total - 1U; }
    if (due > next + 1U) { a->dropped += due - next; return (int32_t)due; }
    return (int32_t)next;
}
void asset_av_present(asset_av_t *a, uint32_t frame, uint32_t samples)
{
    int64_t us = ((int64_t)samples - asset_av_sample(a, frame)) * 1000000 / a->rate;
    if (!a->presented || us < a->offset_min_us) { a->offset_min_us = us; }
    if (!a->presented || us > a->offset_max_us) { a->offset_max_us = us; }
    if (samples >= asset_av_sample(a, frame + 1U)) { ++a->late; }
    ++a->presented; a->offset_sum_us += us;
}
asset_error_t asset_av_band(const asset_entry_t *v, uint32_t frame, uint32_t band, asset_block_t *b)
{
    asset_error_t error = asset_entry_block(v, frame, band, b);
    while (!error && b->codec == ASSET_SKIP && frame) { error = asset_entry_block(v, --frame, band, b); }
    return error;
}
