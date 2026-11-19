#include <windows.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"
#include "ui_bench.h"
#include "ui_demo.h"
#include "draw_prof.h"
#include "sim_assets.h"
#include "sim_assets_scene.h"
#include "ui_fan.h"
#include "input_core.h"
#include "sys_metrics.h"

#define SIM_WIDTH 240U
#define SIM_HEIGHT 240U
#define SIM_STEP_MS 16U

typedef struct {
    bool dump;
    bool bench;
    bool swapped;
    bool prof;
    ui_demo_profile_t demo;
    uint32_t count;
    uint32_t band_rows;
    const char *output;
    ui_bench_kind_t scene;
    const char *input;
    bool print_state;
    bool memory;
    bool metrics;
} sim_options_t;

static uint16_t sim_frame[SIM_WIDTH * SIM_HEIGHT];
static uint32_t sim_tick;
static uint64_t sim_bands;
static uint64_t sim_bytes;
static bool sim_flush_failed;
static bool sim_perf = true;
static ui_bench_kind_t sim_window_scene;
#if LV_PROF
static draw_prof_state_t sim_profile;
static draw_prof_state_t sim_worker_profile;
static DWORD sim_profile_owner;
static draw_prof_state_t *sim_prof_context(void)
{
    return GetCurrentThreadId() == sim_profile_owner ? &sim_profile : &sim_worker_profile;
}
static uint32_t sim_prof_clock(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (uint32_t)now.QuadPart;
}
#endif

static uint32_t sim_get_tick(void)
{
    return sim_tick;
}

static bool sim_parse_number(const char *text, uint32_t maximum, uint32_t *value)
{
    char *end;
    if(text[0] < '0' || text[0] > '9') return false;
    errno = 0;
    unsigned long parsed = strtoul(text, &end, 10);
    if(errno != 0 || *end != '\0' || parsed > maximum) return false;
    *value = (uint32_t)parsed;
    return true;
}

static bool sim_parse(int argc, char **argv, sim_options_t *options)
{
    memset(options, 0, sizeof(*options));
    options->band_rows = 34;
    if(argc == 1) return true;
    int index;
    if(strcmp(argv[1], "--dump") == 0 && argc >= 4) {
        options->dump = true;
        /* Bound work for malformed command lines while allowing many demo cycles. */
        if(!sim_parse_number(argv[2], 600000U, &options->count)) return false;
        options->output = argv[3];
        index = 4;
    }
    else if((strcmp(argv[1], "--bench") == 0 || strcmp(argv[1], "--prof") == 0) && argc >= 3) {
        options->bench = true;
        options->prof = strcmp(argv[1], "--prof") == 0;
        if(!sim_parse_number(argv[2], 1000000U, &options->count) || options->count == 0) return false;
        index = 3;
    }
    else index = 1;
    while(index < argc) {
        if(strcmp(argv[index], "--print-state") == 0) {
            options->print_state = true; ++index; continue;
        }
        if(index + 1 >= argc) return false;
        const char *key = argv[index++];
        const char *value = argv[index++];
        if(strcmp(key, "--scene") == 0) {
            if(strcmp(value, "fan") == 0) options->scene = UI_BENCH_FAN;
            else if(strcmp(value, "full") == 0) options->scene = UI_BENCH_FULL;
            else return false;
        }
        else if(strcmp(key, "--demo") == 0) {
            if(strcmp(value, "sweep") == 0) options->demo = UI_DEMO_SWEEP;
            else if(strcmp(value, "realistic") == 0) options->demo = UI_DEMO_REALISTIC;
            else if(strcmp(value, "off") == 0) options->demo = UI_DEMO_OFF;
            else return false;
        }
        else if(strcmp(key, "--format") == 0) {
            if(strcmp(value, "rgb565") == 0) options->swapped = false;
            else if(strcmp(value, "rgb565s") == 0) options->swapped = true;
            else return false;
        }
        else if(strcmp(key, "--band-rows") == 0 && options->bench) {
            if(!sim_parse_number(value, SIM_HEIGHT, &options->band_rows) || options->band_rows == 0) return false;
        }
        else if(strcmp(key, "--input") == 0) options->input = value;
        else if(options->bench && (strcmp(key, "--mem") == 0 || strcmp(key, "--metrics") == 0)) {
            if(strcmp(value, "0") && strcmp(value, "1")) return false;
            if(!strcmp(key, "--mem")) options->memory = !strcmp(value, "1");
            else options->metrics = !strcmp(value, "1");
        }
        else return false;
    }
    if((options->input || options->print_state) && (!options->dump || options->scene != UI_BENCH_FAN)) return false;
    return true;
}

static bool sim_input_script(const char *script)
{
    if(!script) return true;
    if(!*script) return false;
    while(*script) {
        char command[32] = "INPUT ";
        size_t n = 6;
        while(*script && *script != ',') {
            if(n == sizeof(command) - 1) return false;
            command[n++] = *script++;
        }
        command[n] = 0;
        input_event_t event;
        bool query;
        if(input_parse(command, &event, &query) != 1 || query) return false;
        ui_fan_input(event.steps, event.click);
        if(*script == ',' && !*++script) return false;
    }
    return true;
}

static void sim_print_state(void)
{
    const ui_ctrl_t *ctrl = ui_fan_control();
    printf("STATE speed=%u mode=%u heat=%u focus=%s demo=%s\n",
        ctrl->speed_pct, ctrl->mode, ctrl->heat_level,
        ctrl->focus == UI_CTRL_SPEED ? "speed" : ctrl->focus == UI_CTRL_MODE ? "mode" : "heat", ui_demo_name());
}

static void sim_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    int32_t width = lv_area_get_width(area);
    int32_t height = lv_area_get_height(area);
    uint32_t stride = lv_display_get_buf_active(disp)->header.stride;
    if(area->x1 < 0 || area->y1 < 0 || area->x2 >= (int32_t)SIM_WIDTH ||
       area->y2 >= (int32_t)SIM_HEIGHT || width <= 0 || height <= 0 ||
       (uint32_t)width * 2U > stride) {
        sim_flush_failed = true;
        lv_display_flush_ready(disp);
        return;
    }
    bool swapped = lv_display_get_color_format(disp) == LV_COLOR_FORMAT_RGB565_SWAPPED;
    for(int32_t y = 0; y < height; ++y) {
        const uint8_t *row = pixels + (uint32_t)y * stride;
        for(int32_t x = 0; x < width; ++x) {
            uint16_t lo = row[(uint32_t)x * 2U];
            uint16_t hi = row[(uint32_t)x * 2U + 1U];
            sim_frame[(uint32_t)(area->y1 + y) * SIM_WIDTH + (uint32_t)(area->x1 + x)] =
                swapped ? (uint16_t)((lo << 8) | hi) : (uint16_t)(lo | (hi << 8));
        }
    }
    ++sim_bands;
    sim_bytes += (uint64_t)(uint32_t)width * (uint32_t)height * 2U;
    lv_display_flush_ready(disp);
}

static void sim_put_u32(uint8_t *destination, uint32_t value)
{
    for(uint32_t i = 0; i < 4; ++i) destination[i] = (uint8_t)(value >> (8U * i));
}

static bool sim_write_bmp(const char *path)
{
    uint8_t header[54] = {0};
    uint8_t row[SIM_WIDTH * 3U];
    header[0] = 'B';
    header[1] = 'M';
    sim_put_u32(header + 2, 54U + SIM_WIDTH * SIM_HEIGHT * 3U);
    sim_put_u32(header + 10, 54);
    sim_put_u32(header + 14, 40);
    sim_put_u32(header + 18, SIM_WIDTH);
    sim_put_u32(header + 22, SIM_HEIGHT);
    header[26] = 1;
    header[28] = 24;
    sim_put_u32(header + 34, SIM_WIDTH * SIM_HEIGHT * 3U);
    FILE *file = fopen(path, "wb");
    if(file == NULL) return false;
    bool ok = fwrite(header, 1, sizeof(header), file) == sizeof(header);
    for(uint32_t y = SIM_HEIGHT; y > 0 && ok; --y) {
        for(uint32_t x = 0; x < SIM_WIDTH; ++x) {
            uint32_t pixel = sim_frame[(y - 1U) * SIM_WIDTH + x];
            row[x * 3U] = (uint8_t)((pixel & 31U) * 255U / 31U);
            row[x * 3U + 1U] = (uint8_t)(((pixel >> 5) & 63U) * 255U / 63U);
            row[x * 3U + 2U] = (uint8_t)((pixel >> 11) * 255U / 31U);
        }
        ok = fwrite(row, 1, sizeof(row), file) == sizeof(row);
    }
    if(fclose(file) != 0) ok = false;
    return ok;
}

static void sim_render(lv_display_t *disp, uint32_t now_ms)
{
    sim_tick = now_ms;
    ui_bench_step(now_ms);
    lv_timer_handler();
    /* Also render the final sub-step (including --dump 0) before returning. */
    lv_refr_now(disp);
}

static int sim_headless(const sim_options_t *options)
{
#if !LV_PROF
    if(options->prof) { fprintf(stderr, "Profiler disabled; configure -DLV_PROF=ON\n"); return 2; }
#endif
    uint32_t buffer_bytes = SIM_WIDTH * options->band_rows * 2U;
    void *buffer_a = calloc(1, buffer_bytes);
    void *buffer_b = calloc(1, buffer_bytes);
    if(buffer_a == NULL || buffer_b == NULL) {
        free(buffer_a);
        free(buffer_b);
        return 1;
    }
    lv_tick_set_cb(sim_get_tick);
    lv_display_t *disp = lv_display_create(SIM_WIDTH, SIM_HEIGHT);
    if(disp == NULL) {
        free(buffer_a);
        free(buffer_b);
        return 1;
    }
    lv_display_set_color_format(disp, options->swapped ? LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers_with_stride(disp, buffer_a, buffer_b, buffer_bytes,
                                       SIM_WIDTH * 2U, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, sim_flush);
    lv_sysmon_hide_performance(disp);
    lv_sysmon_performance_pause(disp);
    if(options->memory) lv_sysmon_show_memory(disp);
    else lv_sysmon_hide_memory(disp);
    ui_bench_create(disp, options->scene);
    if(!sim_input_script(options->input)) {
        fprintf(stderr, "Invalid input script\n");
        lv_display_delete(disp); free(buffer_a); free(buffer_b); return 2;
    }
    sim_render(disp, 0);
    int result = 0;
    if(options->dump) {
        while(sim_tick < options->count) {
            uint32_t remaining = options->count - sim_tick;
            sim_render(disp, sim_tick + (remaining < SIM_STEP_MS ? remaining : SIM_STEP_MS));
        }
        if(!sim_write_bmp(options->output)) {
            fprintf(stderr, "Cannot write BMP: %s\n", options->output);
            result = 1;
        }
    }
    else {
        LARGE_INTEGER frequency;
        if(!QueryPerformanceFrequency(&frequency)) result = 1;
        else {
            double minimum = 1.0e30;
            double maximum = 0;
            double sum = 0;
            sys_hist_t histogram = {0};
            sys_counter_t counter = {0};
            LARGE_INTEGER workload_start, workload_end;
            sim_bands = 0;
            sim_bytes = 0;
#if LV_PROF
            if(options->prof) {
                sim_profile_owner = GetCurrentThreadId();
                draw_prof_start(&sim_worker_profile, sim_prof_clock);
                draw_prof_start(&sim_profile, sim_prof_clock);
                draw_prof_set_context(sim_prof_context);
            }
#endif
            QueryPerformanceCounter(&workload_start);
            for(uint32_t frame = 1; frame <= options->count; ++frame) {
                LARGE_INTEGER start, end;
                sim_tick = frame * SIM_STEP_MS;
                ui_bench_step(sim_tick);
                QueryPerformanceCounter(&start);
                lv_timer_handler();
                lv_refr_now(disp);
                QueryPerformanceCounter(&end);
                double us = (double)(end.QuadPart - start.QuadPart) * 1000000.0 / (double)frequency.QuadPart;
                if(options->metrics) {
                    sys_hist_add(&histogram, (uint32_t)us);
                    (void)sys_counter_extend(&counter, (uint32_t)end.QuadPart);
                }
                if(us < minimum) minimum = us;
                if(us > maximum) maximum = us;
                sum += us;
            }
            QueryPerformanceCounter(&workload_end);
#if LV_PROF
            if(options->prof) {
                draw_prof_stop();
                draw_prof_merge(&sim_profile, &sim_worker_profile);
            }
#endif
            printf("scene=%s format=%s frames=%u band_rows=%u buffers=2 "
                   "render_us min=%.2f avg=%.2f max=%.2f bands=%llu bands_per_frame=%.3f "
                   "bytes=%llu bytes_per_frame=%.3f demo=%s profiler_build=%d\n",
                   options->scene == UI_BENCH_FAN ? "fan" : "full",
                   options->swapped ? "rgb565s" : "rgb565", (unsigned)options->count,
                   (unsigned)options->band_rows, minimum, sum / options->count, maximum,
                   (unsigned long long)sim_bands, (double)sim_bands / options->count,
                   (unsigned long long)sim_bytes, (double)sim_bytes / options->count,
                   ui_demo_name(), LV_PROF);
            /* Only on request: existing bench consumers parse a single line. */
            if(options->metrics || options->memory) printf("SYS HOST metrics=%u mem=%u workload_us/frame=%.3f p95_us=%lu\n",
                options->metrics, options->memory,
                (double)(workload_end.QuadPart - workload_start.QuadPart) * 1000000.0 /
                    (double)frequency.QuadPart / options->count,
                (unsigned long)sys_hist_percentile(&histogram, 95));
#if LV_PROF
            if(options->prof) {
                char report[2048];
                draw_prof_report(&sim_profile, (uint32_t)frequency.QuadPart, options->count,
                    (uint64_t)(sum * (double)frequency.QuadPart / 1000000.0), report, sizeof(report));
                printf("%s", report);
            }
#endif
        }
    }
    if(sim_flush_failed) {
        fprintf(stderr, "Invalid flush area or stride\n");
        result = 1;
    }
    if(options->print_state) sim_print_state();
    lv_display_delete(disp);
    free(buffer_a);
    free(buffer_b);
    return result;
}

static void sim_key(lv_event_t *event)
{
    uint32_t key = lv_event_get_key(event);
    ui_fan_key(key);
    lv_display_t *disp = lv_event_get_user_data(event);
    if(key == 'p' || key == 'P') {
        sim_perf = !sim_perf;
        if(sim_perf) lv_sysmon_show_performance(disp);
        else lv_sysmon_hide_performance(disp);
    }
    else if(key == 'b' || key == 'B') {
        sim_window_scene = sim_window_scene == UI_BENCH_FAN ? UI_BENCH_FULL : UI_BENCH_FAN;
        ui_bench_create(disp, sim_window_scene);
        lv_indev_t *keypad = lv_windows_acquire_keypad_indev(disp);
        lv_indev_set_group(keypad, sim_window_scene == UI_BENCH_FAN ? ui_fan_group() : lv_group_get_default());
    }
}

static int sim_window(void)
{
    lv_display_t *disp = lv_windows_create_display(L"Dryer fan | P: performance | B: scene",
                                                   SIM_WIDTH, SIM_HEIGHT, 200, true, true);
    if(disp == NULL) return 1;
    lv_lock();
    lv_sysmon_hide_memory(disp);
    lv_indev_t *pointer = lv_windows_acquire_pointer_indev(disp);
    lv_indev_t *keypad = lv_windows_acquire_keypad_indev(disp);
    if(pointer == NULL || keypad == NULL) {
        lv_unlock();
        return 1;
    }
    ui_bench_create(disp, UI_BENCH_FAN);
    lv_indev_set_group(keypad, ui_fan_group());
    lv_obj_t *screen = lv_display_get_screen_active(disp);
    lv_group_add_obj(lv_group_get_default(), screen);
    lv_obj_add_event_cb(screen, sim_key, LV_EVENT_KEY, disp);
    lv_sysmon_show_performance(disp);
    lv_unlock();
    ULONGLONG start = GetTickCount64();
    for(;;) {
        lv_lock();
        /* The window thread owns display deletion; do not dereference it after close. */
        if(lv_display_get_next(NULL) == NULL) {
            lv_unlock();
            return 0;
        }
        ui_bench_step((uint32_t)(GetTickCount64() - start));
        lv_unlock();
        lv_timer_handler();
        Sleep(4);
    }
}

/* Headless runs are scripted (ctest, agents): a crash must fail the caller
 * with an exit code, not park a modal error box on the desktop. */
static void sim_quiet_crashes(int argc, char **argv)
{
    static const char *const headless[] = {"--dump", "--bench", "--prof", "--dump-frame", "--bench-play"};
    for(int i = 1; i < argc; i++) {
        for(size_t k = 0; k < sizeof(headless) / sizeof(headless[0]); k++) {
            if(strcmp(argv[i], headless[k]) == 0) {
                SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
                _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
                return;
            }
        }
    }
}

int main(int argc, char **argv)
{
    sim_quiet_crashes(argc, argv);
    int scene_result = sim_assets_scene_main(argc, argv);
    if (scene_result >= 0) return scene_result;
    int asset_result = sim_assets_main(argc, argv);
    if(asset_result >= 0) return asset_result;
    sim_options_t options;
    if(!sim_parse(argc, argv, &options)) {
        fprintf(stderr, "Usage: spi_sim [--dump time_ms out.bmp | --bench frames | --prof frames] "
                        "[--scene fan|full] [--demo off|sweep|realistic] [--format rgb565|rgb565s] [--band-rows 1..240 (bench)] "
                        "[--mem 0|1 --metrics 0|1 (bench)] [--input +5,click,-1 --print-state (fan dump)]\n");
        return 2;
    }
    ui_demo_set_profile(options.demo);
    lv_init();
    if(!options.dump && !options.bench) return sim_window();
    /* LVGL's Windows OS backend uses TerminateThread in global draw teardown.
     * Keep the renderer process-scoped: CRT exit must not inherit a heap lock
     * from a worker terminated during its allocator cleanup. */
    return sim_headless(&options);
}
