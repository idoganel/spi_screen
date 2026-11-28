#ifndef LVPORT_MODEL_H
#define LVPORT_MODEL_H
#include <stdint.h>
typedef enum { LVPORT_DTCM8S, LVPORT_DTCM8C, LVPORT_DMEM16, LVPORT_MODE_COUNT } lvport_mode_t;
typedef struct { const char *name; uint8_t dmem, swapped, swap, native; } lvport_mode_info_t;
extern const lvport_mode_info_t lvport_modes[LVPORT_MODE_COUNT];
typedef enum {
    LVPORT_STATS, LVPORT_MODE, LVPORT_SCENE, LVPORT_PERF,
    LVPORT_PAUSE, LVPORT_RESUME, LVPORT_BENCH, LVPORT_PROF, LVPORT_DEMO,
    LVPORT_ASSET_PAUSE, LVPORT_ASSET_RETURN, LVPORT_INPUT, LVPORT_MEM,
    LVPORT_APP,  /* APP: state and hook counters of the demo scene */
#if CC35_LVGL_DEMOS
    LVPORT_DEMO_RESULT
#endif
} lvport_operation_t;
/* Scene values 0..3 are fan, full, assets and app. */
#define LVPORT_LVDEMOS_OFFSET 3U
typedef struct { lvport_operation_t operation; unsigned value; } lvport_request_t;
/* 1 valid LV command, -1 malformed LV command, 0 another command. */
int lvport_parse(const char *line, lvport_request_t *request);
typedef struct {
    uint64_t render, wait, swap, busy, bands, bytes;
    uint32_t frames;
} lvport_counts_t;
typedef struct {
    uint32_t fps_milli, bands_milli, bytes, render_us, wait_us, swap_us, busy_permille;
} lvport_summary_t;
void lvport_summarize(const lvport_counts_t *counts, uint32_t ms, uint32_t hz, lvport_summary_t *out);
#endif
