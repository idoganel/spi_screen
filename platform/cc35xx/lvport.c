#include "lvport.h"
#include "lvport_model.h"
#include "lcd_buffers.h"
#include "st7789.h"
#include "lcd_console.h"
#include "prof.h"
#include "bringup.h"
#include "lvgl.h"
#include "ui_bench.h"
#include "ui_demo.h"
#include "draw_prof.h"
#include "idle.h"
#include "sys_stats.h"
#include "asset_player.h"
#include "ui_assets.h"
#include "input_lvgl.h"
#include "ui_fan.h"
#include "demo_app.h"
#include "ui_app.h"
#include "fan.h"
#if CC35_LVGL_DEMOS
#include "lvdemos/ui_lvdemos.h"
#endif
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <FreeRTOS.h>
#include <task.h>
#include <queue.h>
#include <ti/drivers/Power.h>

#define LVPORT_STACK_BYTES 12288
#define LVPORT_BUFFER_BYTES (ST7789_BAND_PIXELS * 2)
static StackType_t lvport_stack[LVPORT_STACK_BYTES / sizeof(StackType_t)]
    __attribute__((section(".internalRAM.bss.lvstack"), aligned(8)));
static StaticTask_t lvport_task_state;
static StaticQueue_t lvport_request_state, lvport_reply_state;
static uint8_t lvport_request_storage[sizeof(lvport_request_t)], lvport_reply_storage[1];
static QueueHandle_t lvport_requests, lvport_replies;
static TaskHandle_t lvport_task_handle;
static lv_display_t *lvport_display;
static input_event_t lvport_injection;
static bool lvport_input_query;
static lvport_mode_t lvport_mode;
static ui_bench_kind_t lvport_scene;
static int lvport_paused, lvport_perf, lvport_recover;
static int lvport_ready;
static int lvport_pending;
static int lvport_asset_was_paused;
static uint32_t lvport_errors, lvport_window_start, lvport_render_start;
static uint32_t lvport_window_errors;
static uint32_t lvport_idle_start;
static uint64_t lvport_callback_cycles, lvport_render_callbacks;
#if LV_PROF && !LV_TRACE
static draw_prof_state_t lvport_profile __attribute__((section(".internalRAM.bss.lvprof")));
static uint32_t lvport_prof_clock(void)
{
    /* Match render timing by removing transport callbacks from every scope. */
    return prof_cycles() - (uint32_t)lvport_callback_cycles;
}
#endif
static lvport_counts_t lvport_counts;
static st7789_config_t lvport_panel;
/* Only the LVGL task writes; the console reads after the reply queue barrier. */
static char lvport_response[4096] __attribute__((section(".internalRAM.bss.lvresponse")));

static uint32_t lvport_tick(void)
{
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static void lvport_error(void)
{
    ++lvport_errors;
    lvport_recover = 1;
}

static void lvport_wait(lv_display_t *disp)
{
    sys_trace(SYS_TRACE_WAIT, 1);
    uint32_t start = prof_cycles();
    (void)disp;
    if (st7789_wait() != 0) { lvport_error(); }
    uint32_t elapsed = prof_cycles() - start;
    lvport_counts.wait += elapsed;
    lvport_callback_cycles += elapsed;
    sys_trace(SYS_TRACE_WAIT, 0);
    /* lv_refr.c clears flushing after this callback returns. Do not signal
     * flush_ready here: the callback itself is the completion contract. */
}

static void lvport_drain(void)
{
    lvport_wait(lvport_display);
    /* Outside LVGL's wait machinery, explicitly clear its pending last band. */
    lv_display_flush_ready(lvport_display);
}

static void lvport_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    sys_trace(SYS_TRACE_FLUSH, 1);
    uint32_t start = prof_cycles();
    unsigned width = (unsigned)lv_area_get_width(area);
    unsigned height = (unsigned)lv_area_get_height(area);
    unsigned n = width * height;
    uint32_t stride = lv_display_get_buf_active(disp)->header.stride;
    /* With stride_align=1 LVGL packs dirty rectangles; a full band is 16320 B. */
    if (stride != width * 2 || n > ST7789_BAND_PIXELS) {
        lvport_error();
    } else if (!lvport_recover) {
        if (lvport_modes[lvport_mode].swap) {
            uint32_t swap_start = prof_cycles();
            st7789_swap_inplace((uint16_t *)pixels, n);
            lvport_counts.swap += prof_cycles() - swap_start;
        }
        if (st7789_set_window((uint16_t)area->x1, (uint16_t)area->y1,
                             (uint16_t)width, (uint16_t)height) != 0 ||
            st7789_write_async(pixels, n, lvport_modes[lvport_mode].native ?
                               ST7789_ORDER_NATIVE : ST7789_ORDER_WIRE) != 0) {
            lvport_error();
        }
    }
    ++lvport_counts.bands;
    lvport_counts.bytes += n * 2;
    lvport_callback_cycles += prof_cycles() - start;
    sys_trace(SYS_TRACE_FLUSH, 0);
}

static void lvport_render_event(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_RENDER_START) {
        sys_trace(SYS_TRACE_RENDER, 1);
        lvport_render_start = prof_cycles();
        lvport_render_callbacks = lvport_callback_cycles;
    } else if (lv_event_get_code(event) == LV_EVENT_RENDER_READY) {
        uint32_t delta = prof_cycles() - lvport_render_start;
        uint64_t callbacks = lvport_callback_cycles - lvport_render_callbacks;
        if (delta >= callbacks) { lvport_counts.render += delta - callbacks; }
        ++lvport_counts.frames;
        sys_trace(SYS_TRACE_RENDER, 0);
    }
}

static void lvport_reset_counts(void)
{
    memset(&lvport_counts, 0, sizeof(lvport_counts));
    lvport_window_start = lvport_tick();
    lvport_window_errors = lvport_errors;
    lvport_idle_start = cc35_idle_ticks();
}

uint32_t lvport_idle_percent(void)
{
    uint32_t ticks = pdMS_TO_TICKS(lvport_tick() - lvport_window_start);
    uint32_t idle = ticks ? (uint32_t)((uint64_t)(cc35_idle_ticks() - lvport_idle_start) * 100 / ticks) : 0;
    return idle > 100 ? 100 : idle;
}

static void lvport_set_mode(lvport_mode_t mode)
{
    lvport_drain();
    const st7789_config_t *current = st7789_current_panel();
    if (current) { lvport_panel = *current; }
    lvport_mode = mode;
    lv_display_set_color_format(lvport_display, lvport_modes[mode].swapped ?
        LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(lvport_display,
        lcd_buffers_get(LCD_BUFFERS_LVGL, lvport_modes[mode].dmem, 0),
        lcd_buffers_get(LCD_BUFFERS_LVGL, lvport_modes[mode].dmem, 1),
        LVPORT_BUFFER_BYTES, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_invalidate(lv_display_get_screen_active(lvport_display));
    lvport_reset_counts();
}

static void lvport_scene_create(void)
{
    ui_assets_stop();
#if CC35_LVGL_DEMOS
    if ((unsigned)lvport_scene > LVPORT_LVDEMOS_OFFSET) {
        ui_lvdemos_create(lvport_display, (ui_lvdemos_scene_t)((unsigned)lvport_scene - LVPORT_LVDEMOS_OFFSET));
        return;
    }
#endif
    if ((unsigned)lvport_scene == 2) {
        if (asset_player_scene(lvport_display) == 0) { return; }
        lvport_scene = UI_BENCH_FAN;
        ++lvport_errors;
    }
    if ((unsigned)lvport_scene == 3) {
        /* Demo: watch / fan / video state machine driven by the NAV and FUNC buttons. */
        demo_app_create(lvport_display, lvport_tick());
        return;
    }
    ui_bench_create(lvport_display, lvport_scene);
}

/* The screen owns no fan state: a user change goes straight to the driver, and the
 * driver's measured RPM and duty come back on a 4 Hz timer (fan_status() takes a
 * critical section, so it is not polled per frame). */
static void lvport_fan_command(uint8_t pct)
{
    (void)fan_set_duty(pct);
}

static void lvport_fan_feed(uint32_t now)
{
    static uint32_t next;
    bool app = (unsigned)lvport_scene == 3;
    /* Sweep/realistic benchmarks and the other scenes never see the feed. */
    if ((int32_t)(now - next) < 0 ||
        !(app || ((unsigned)lvport_scene == UI_BENCH_FAN && ui_demo_get_profile() == UI_DEMO_LIVE))) {
        return;
    }
    next = now + 250;
    fan_status_t fan;
    fan_status(&fan);
    uint16_t rpm = fan.rpm > 0xFFFFu ? 0xFFFFu : (uint16_t)fan.rpm;
    if (app) { ui_app_set_rpm(rpm); }
    else { ui_fan_set_live(rpm, fan.duty_pct); }
}

static void lvport_frame(uint32_t scene_ms)
{
    uint32_t frames_before = lvport_counts.frames;
    sys_trace(SYS_TRACE_REFRESH, 1);
    uint32_t start = prof_cycles();
    uint64_t waits = lvport_counts.wait;
    lvport_fan_feed(lvport_tick());
    if ((unsigned)lvport_scene == 3) { demo_app_step(lvport_tick()); }
    else if ((unsigned)lvport_scene < 2) { ui_bench_step(scene_ms); }
    lv_timer_handler();
    lv_refr_now(lvport_display);
    lvport_drain();
    uint32_t delta = prof_cycles() - start;
    if (lvport_counts.frames != frames_before) {
        sys_stats_refresh(prof_cycles_to_us(delta), (uint32_t)(prof_runtime_ticks() * 8));
    }
    sys_trace(SYS_TRACE_REFRESH, 0);
    uint64_t blocked = lvport_counts.wait - waits;
    if (delta >= blocked) { lvport_counts.busy += delta - blocked; }
    if (lvport_recover) {
        if (!st7789_timeout_latched() &&
            (st7789_current_panel() != NULL || st7789_init(&lvport_panel) == 0)) {
            lvport_recover = 0;
            lv_obj_invalidate(lv_display_get_screen_active(lvport_display));
        }
    }
}

static void lvport_report(char *out, size_t capacity)
{
    lv_mem_monitor_t memory;
    lvport_summary_t s;
    lv_mem_monitor(&memory);
    TaskStatus_t task_status;
    vTaskGetInfo(NULL, &task_status, pdTRUE, eInvalid);
    uint32_t ms = lvport_tick() - lvport_window_start;
    lvport_summarize(&lvport_counts, ms, prof_hz(), &s);
    st7789_window_stats_t windows = st7789_window_stats();
    const char *scene = (unsigned)lvport_scene == 2 ? "assets" : (unsigned)lvport_scene == 3 ? "app" :
        lvport_scene == UI_BENCH_FAN ? "fan" : "full";
#if CC35_LVGL_DEMOS
    if ((unsigned)lvport_scene > LVPORT_LVDEMOS_OFFSET) {
        scene = ui_lvdemos_name((ui_lvdemos_scene_t)((unsigned)lvport_scene - LVPORT_LVDEMOS_OFFSET));
    }
#endif
    snprintf(out, capacity,
        "LV %s scene=%s window_ms=%lu frames=%lu fps=%lu.%03lu bands/frame=%lu.%03lu bytes/frame=%lu "
        "render_us=%lu wait_us=%lu swap_us=%lu task_busy_pct=%lu.%01lu idle_pct=%lu demo=%s "
        "pool_used=%lu pool_free=%lu pool_high=%lu stack_free_min=%lu/%u errors=%lu windows_cmd=%lu windows_continued=%lu\r\n",
        lvport_modes[lvport_mode].name, scene,
        (unsigned long)ms, (unsigned long)lvport_counts.frames,
        (unsigned long)(s.fps_milli / 1000), (unsigned long)(s.fps_milli % 1000),
        (unsigned long)(s.bands_milli / 1000), (unsigned long)(s.bands_milli % 1000),
        (unsigned long)s.bytes, (unsigned long)s.render_us, (unsigned long)s.wait_us,
        (unsigned long)s.swap_us, (unsigned long)(s.busy_permille / 10),
        (unsigned long)(s.busy_permille % 10),
        (unsigned long)lvport_idle_percent(), ui_demo_name(),
        (unsigned long)(memory.total_size - memory.free_size), (unsigned long)memory.free_size,
        (unsigned long)memory.max_used,
        (unsigned long)(task_status.usStackHighWaterMark * sizeof(StackType_t)),
        LVPORT_STACK_BYTES, (unsigned long)(lvport_errors - lvport_window_errors),
        (unsigned long)windows.windows_cmd, (unsigned long)windows.windows_continued);
    if ((unsigned)lvport_scene == 2) {
        size_t used = strlen(out);
        snprintf(out + used, capacity - used, "ASSET LV src=%s\r\n", asset_player_source());
    }
    if ((unsigned)lvport_scene == 3) {
        size_t used = strlen(out);
        demo_app_report(out + used, capacity - used);
    }
}

static void lvport_frame_paced(uint32_t origin)
{
    uint32_t start = lvport_tick();
    lvport_frame(start - origin);
    uint32_t elapsed = lvport_tick() - start;
    /* Cap light scenes at the simulator's 16 ms cadence; never add a full
     * frame delay after a wire-bound refresh. Console must still get a turn. */
    if (elapsed < 16) { vTaskDelay(pdMS_TO_TICKS(16 - elapsed)); }
    else { taskYIELD(); }
}

static void lvport_bench(unsigned seconds)
{
    ui_ctrl_t saved_control = *ui_fan_control();
    lvport_mode_t saved_mode = lvport_mode;
    ui_demo_profile_t saved_demo = ui_demo_get_profile();
    if (lvport_paused) {
        strcpy(lvport_response, "ERROR LV RESUME before LV BENCH\r\n"); return;
    }
    lv_sysmon_hide_performance(lvport_display);
    lv_sysmon_performance_pause(lvport_display);
    strcpy(lvport_response, "LV BENCH band_rows=34 buffers=2 warmup_ms=256 CPU=LVGL-task-share idle=RTOS-idle-task\r\n");
    for(unsigned demo = 0; demo < (lvport_scene == UI_BENCH_FAN ? 2U : 1U); ++demo) {
        ui_demo_set_profile(lvport_scene == UI_BENCH_FAN ? (ui_demo_profile_t)demo : saved_demo);
        for (unsigned mode = 0; mode < LVPORT_MODE_COUNT; ++mode) {
            lvport_set_mode((lvport_mode_t)mode);
            lvport_scene_create();
            uint32_t origin = lvport_tick();
            while (lvport_tick() - origin < 256) {
                lvport_frame_paced(origin);
            }
            lvport_reset_counts();
            while (lvport_tick() - lvport_window_start < seconds * 1000) {
                lvport_frame_paced(origin);
            }
            size_t used = strlen(lvport_response);
            lvport_report(lvport_response + used, sizeof(lvport_response) - used);
        }
    }
    if (lvport_scene == UI_BENCH_FAN) {
        strcat(lvport_response, "Full comparison: LV SCENE full then LV BENCH\r\n");
    }
    ui_demo_set_profile(saved_demo);
    ui_fan_set_control(&saved_control);
    lvport_set_mode(saved_mode);
    if (lvport_perf) {
        lv_sysmon_performance_resume(lvport_display);
        lv_sysmon_show_performance(lvport_display);
    }
}

static void lvport_execute(const lvport_request_t *r)
{
    strcpy(lvport_response, "LV OK\r\n");
    switch (r->operation) {
    case LVPORT_ASSET_PAUSE:
        lvport_asset_was_paused = lvport_paused;
        lvport_drain(); lvport_paused = 1;
        sys_stats_refresh_pause();
        lcd_buffers_release(LCD_BUFFERS_LVGL); break;
    case LVPORT_ASSET_RETURN:
        if ((unsigned)lvport_scene == 2) { lvport_scene_create(); }
        if (!r->value) {
            if (lcd_buffers_claim(LCD_BUFFERS_LVGL)) { ++lvport_errors; break; }
            lvport_paused = 0;
            lvport_set_mode(lvport_mode);
        }
        break;
    case LVPORT_APP:
        if ((unsigned)lvport_scene == 3) { demo_app_report(lvport_response, sizeof(lvport_response)); }
        else { strcpy(lvport_response, "ERROR APP needs LV SCENE app\r\n"); }
        break;
    case LVPORT_INPUT:
        input_lvgl_execute(lvport_injection, lvport_input_query, lvport_response, sizeof(lvport_response));
        break;
    case LVPORT_STATS:
        lvport_report(lvport_response, sizeof(lvport_response)); lvport_reset_counts(); break;
    case LVPORT_PAUSE:
        lvport_drain(); lvport_paused = 1;
        sys_stats_refresh_pause();
        lcd_buffers_release(LCD_BUFFERS_LVGL); break;
    case LVPORT_RESUME:
        if (lvport_paused && lcd_buffers_claim(LCD_BUFFERS_LVGL) != 0) {
            strcpy(lvport_response, "ERROR buffers busy\r\n"); break;
        }
        lvport_paused = 0; lvport_set_mode(lvport_mode); break;
    case LVPORT_MODE:
        if (lvport_paused) { strcpy(lvport_response, "ERROR LV RESUME before LV MODE\r\n"); }
        else { lvport_set_mode((lvport_mode_t)r->value); }
        break;
    case LVPORT_SCENE:
#if CC35_LVGL_DEMOS
        if (r->value == UI_BENCH_FAN && (unsigned)lvport_scene > LVPORT_LVDEMOS_OFFSET) {
            ui_demo_set_profile(UI_DEMO_LIVE);
        }
#endif
        lvport_scene = (ui_bench_kind_t)r->value;
        lvport_scene_create(); lvport_reset_counts();
        if (r->value == 2 && (unsigned)lvport_scene != 2) {
            strcpy(lvport_response, "ERROR asset scene unavailable; select a valid pack/ANIM (frame <=43200 B)\r\n");
        }
        break;
    case LVPORT_PERF:
        lvport_perf = (int)r->value;
        if (lvport_perf) {
            lv_sysmon_performance_resume(lvport_display); lv_sysmon_show_performance(lvport_display);
        } else {
            lv_sysmon_hide_performance(lvport_display); lv_sysmon_performance_pause(lvport_display);
        }
        lvport_reset_counts(); break;
    case LVPORT_MEM:
        if (r->value) { lv_sysmon_show_memory(lvport_display); }
        else { lv_sysmon_hide_memory(lvport_display); }
        lvport_reset_counts(); break;
    case LVPORT_BENCH: lvport_bench(r->value); break;
    case LVPORT_DEMO:
        ui_demo_set_profile((ui_demo_profile_t)r->value);
        lvport_scene_create(); lvport_reset_counts(); break;
#if CC35_LVGL_DEMOS
    case LVPORT_DEMO_RESULT:
        if ((unsigned)lvport_scene == LVPORT_LVDEMOS_OFFSET + UI_LVDEMOS_BENCHMARK) {
            ui_lvdemos_benchmark_result(lvport_response, sizeof(lvport_response));
        } else { strcpy(lvport_response, "ERROR LV DEMO RESULT needs LV SCENE benchmark\r\n"); }
        break;
#endif
    case LVPORT_PROF:
#if LV_TRACE
        strcpy(lvport_response, "ERROR LV PROF unavailable in timeline build; use SYS TRACE on|dump\r\n");
#elif LV_PROF
        if(lvport_paused) { strcpy(lvport_response, "ERROR LV RESUME before LV PROF\r\n"); break; }
        lv_sysmon_hide_performance(lvport_display);
        lv_sysmon_performance_pause(lvport_display);
        lvport_scene_create();
        {
            uint32_t origin = lvport_tick();
            while(lvport_tick() - origin < 256) lvport_frame_paced(origin);
            lvport_reset_counts();
            draw_prof_start(&lvport_profile, lvport_prof_clock);
            while(lvport_tick() - lvport_window_start < r->value * 1000) lvport_frame_paced(origin);
            draw_prof_stop();
            lvport_report(lvport_response, sizeof(lvport_response));
            size_t used = strlen(lvport_response);
            draw_prof_report(&lvport_profile, prof_hz(), lvport_counts.frames, lvport_counts.render,
                lvport_response + used, sizeof(lvport_response) - used);
        }
        if(lvport_perf) {
            lv_sysmon_performance_resume(lvport_display); lv_sysmon_show_performance(lvport_display);
        }
        lvport_reset_counts();
#else
        strcpy(lvport_response, "ERROR profiler disabled; rebuild LV_PROF=1\r\n");
#endif
        break;
    }
}

static void lvport_task(void *arg)
{
    lvport_request_t request;
    uint8_t done = 1;
    (void)arg;
    /* DWT/SysTick profiling must include DMA waits: disable tickless sleep. */
    (void)Power_disablePolicy();
    lv_init();
    lv_tick_set_cb(lvport_tick);
    lvport_display = lv_display_create(ST7789_WIDTH, ST7789_HEIGHT);
    if (!lvport_display || lcd_buffers_claim(LCD_BUFFERS_LVGL) != 0) {
        strcpy(lvport_response, "ERROR LVGL initialization\r\n");
        xQueueSend(lvport_replies, &done, 0);
        vTaskSuspend(NULL);
    }
    lv_display_set_flush_cb(lvport_display, lvport_flush);
    lv_display_set_flush_wait_cb(lvport_display, lvport_wait);
    lv_display_add_event_cb(lvport_display, lvport_render_event, LV_EVENT_RENDER_START, NULL);
    lv_display_add_event_cb(lvport_display, lvport_render_event, LV_EVENT_RENDER_READY, NULL);
    lvport_mode = LVPORT_DTCM8S;
    lvport_panel = st7789_panel_240x240;
    for (unsigned i = 0; i < LVPORT_MODE_COUNT; ++i) {
        if (strcmp(LVPORT_DEFAULT_MODE, lvport_modes[i].name) == 0) { lvport_mode = (lvport_mode_t)i; }
    }
    lvport_set_mode(lvport_mode);
    lv_sysmon_hide_performance(lvport_display);
    lv_sysmon_performance_pause(lvport_display);
    lv_sysmon_hide_memory(lvport_display);
    /* Product boot screen: measured RPM, and the knob drives the PWM. */
    ui_demo_set_profile(UI_DEMO_LIVE);
    ui_fan_set_speed_cb(lvport_fan_command);
    ui_bench_create(lvport_display, UI_BENCH_FAN);
    if(input_lvgl_start() != 0) {
        strcpy(lvport_response, "ERROR input initialization\r\n");
        xQueueSend(lvport_replies, &done, 0);
        vTaskSuspend(NULL);
    }
    snprintf(lvport_response, sizeof(lvport_response),
        "LVGL %d.%d.%d mode=%s pool=%u stack=%u DMEM band_rows=34 buffers=2\r\n",
        LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
        lvport_modes[lvport_mode].name, (unsigned)LV_MEM_SIZE, LVPORT_STACK_BYTES);
    lvport_ready = 1;
    xQueueSend(lvport_replies, &done, 0);
    uint32_t memory_at = lvport_tick() - 1000;
    for (;;) {
        if ((uint32_t)(lvport_tick() - memory_at) >= 1000) {
            lv_mem_monitor_t memory;
            lv_mem_monitor(&memory);
            sys_stats_pool((uint32_t)memory.total_size, (uint32_t)memory.free_size,
                (uint32_t)memory.max_used, memory.frag_pct);
            memory_at = lvport_tick();
        }
        if (xQueueReceive(lvport_requests, &request, pdMS_TO_TICKS(1)) == pdTRUE) {
            lvport_execute(&request);
            xQueueSend(lvport_replies, &done, 0);
        }
        if (!lvport_paused) { lvport_frame_paced(0); }
        else { vTaskDelay(pdMS_TO_TICKS(15)); }
    }
}

int lvport_start(void)
{
    uint8_t done;
    lvport_requests = xQueueCreateStatic(1, sizeof(lvport_request_t), lvport_request_storage, &lvport_request_state);
    lvport_replies = xQueueCreateStatic(1, 1, lvport_reply_storage, &lvport_reply_state);
    if (!lvport_requests || !lvport_replies) { return -1; }
    lvport_task_handle = xTaskCreateStatic(lvport_task, "lvgl", sizeof(lvport_stack) / sizeof(StackType_t),
        NULL, CC35_PRIO_MEDIA, lvport_stack, &lvport_task_state);
    if (!lvport_requests || !lvport_replies || !lvport_task_handle) { return -1; }
    lvport_pending = 1;
    if (xQueueReceive(lvport_replies, &done, pdMS_TO_TICKS(5000)) != pdTRUE) { return -1; }
    lvport_pending = 0;
    cc35_console_write(lvport_response);
    return lvport_ready ? 0 : -1;
}

static int lvport_available(void)
{
    uint8_t done;
    /* A timed-out request still owns response/injection storage until its
     * late reply arrives. Never mistake that reply for a later request. */
    if (lvport_pending && xQueueReceive(lvport_replies, &done, 0) == pdTRUE) { lvport_pending = 0; }
    return !lvport_pending;
}

static int lvport_submit(const lvport_request_t *r)
{
    uint8_t done;
    uint32_t ms = 5000;
    if (r->operation == LVPORT_BENCH) { ms += 6u * (r->value * 1000u + 256u); }
    if (r->operation == LVPORT_PROF) { ms += r->value * 1000u; }
    if (!lvport_available() || xQueueSend(lvport_requests, r, 0) != pdTRUE) {
        cc35_console_write("ERROR LV request still pending\r\n"); return -1;
    }
    lvport_pending = 1;
    if (xQueueReceive(lvport_replies, &done, pdMS_TO_TICKS(ms)) != pdTRUE) {
        cc35_console_write("ERROR LV reply timeout; LCD TIMEOUTS / SYS CPU / WIFI STATUS\r\n"); return -1;
    }
    lvport_pending = 0;
    cc35_console_write(lvport_response);
    return 0;
}

int lvport_console_command(const char *line)
{
    if (asset_player_command(line)) { return 1; }
    /* Diagnostics bypass display ownership even if a previous request stalls. */
    if (lcd_console_diagnostics(line)) { return 1; }
    if (!lvport_available()) {
        cc35_console_write("ERROR LV request still pending\r\n"); return 1;
    }
    lvport_request_t request;
    input_btn_event_t btn_event;
    int btn_parsed = input_btn_parse(line, &btn_event);
    if(btn_parsed) {
        if(btn_parsed < 0) cc35_console_write("ERROR INPUT NAV|FUNC SHORT|LONG\r\n");
        else if(!lvport_ready) cc35_console_write("ERROR LVGL unavailable\r\n");
        else if(!input_btn_inject(btn_event)) cc35_console_write("ERROR input queue full/unavailable\r\n");
        else {
            /* Typed events are queued through the input task; the LVGL request only prints the status. */
            lvport_injection = (input_event_t){0, false}; lvport_input_query = true;
            request.operation = LVPORT_INPUT; request.value = 0;
            lvport_submit(&request);
        }
        return 1;
    }
    int input_parsed = input_parse(line, &lvport_injection, &lvport_input_query);
    if(input_parsed) {
        if(input_parsed < 0) cc35_console_write("ERROR INPUT [+1..1000|-1..1000|CLICK|LONG|NAV|FUNC SHORT|LONG]\r\n");
        else if(!lvport_ready) cc35_console_write("ERROR LVGL unavailable\r\n");
        else {
            request.operation = LVPORT_INPUT; request.value = 0;
            lvport_submit(&request);
        }
        return 1;
    }
    int parsed = lvport_parse(line, &request);
    if (parsed < 0) { cc35_console_write("ERROR invalid LV command; HELP\r\n"); return 1; }
    if (parsed) {
        if (!lvport_ready) { cc35_console_write("ERROR LVGL unavailable\r\n"); }
        else { lvport_submit(&request); }
        return 1;
    }
    while (isspace((unsigned char)*line)) { ++line; }
    if (toupper((unsigned char)line[0]) == 'L' && toupper((unsigned char)line[1]) == 'C' &&
        toupper((unsigned char)line[2]) == 'D' && (!line[3] || isspace((unsigned char)line[3]))) {
        if (lvport_ready) {
            request.operation = LVPORT_PAUSE; request.value = 0;
            if (lvport_submit(&request) != 0) { return 1; }
            cc35_console_write("LV paused for LCD; LV RESUME returns display\r\n");
        }
    }
    return 0;
}

void lvport_help(void)
{
    asset_player_help();
    cc35_console_write("LV STATS | LV MODE dtcm8s|dtcm8c|dmem16 | LV SCENE fan|full|assets|app"
#if CC35_LVGL_DEMOS
        "|" UI_LVDEMOS_CHOICES " | LV DEMO RESULT"
#endif
        "\r\n"
        "APP (with LV SCENE app): state, melody, time and hook counters of the watch/fan/video demo\r\n"
        "LV PERF 0|1 | LV MEM 0|1 | LV PAUSE | LV RESUME | LV BENCH [seconds=5,1..60]\r\n"
        "SYS RESET | SYS CPU | SYS MEM | SYS STATS | SYS LOG <250..60000|off>\r\n"
        "LV PROF [seconds=5,1..60] | LV DEMO off|sweep|realistic|live\r\n"
        "INPUT [+1..1000|-1..1000|CLICK|LONG] (alone: input and setpoint state)\r\n");
}

int lvport_asset_pause(void)
{
    if (!lvport_ready) { return -1; }
    lvport_request_t request = {LVPORT_ASSET_PAUSE, 0};
    if (lvport_submit(&request) != 0) { return -1; }
    return lvport_asset_was_paused;
}

#if CC35_HSM_I2S_TEST
int lvport_assets_running(void)
{
    /* Foreground ASSET PLAY holds the console, so it cannot overlap a run.
     * The assets scene can animate on the LVGL task with the console idle. */
    return (unsigned)lvport_scene == 2 && !lvport_paused;
}
#endif

void lvport_asset_return(int was_paused)
{
    lvport_request_t request = {LVPORT_ASSET_RETURN, (unsigned)was_paused};
    lvport_submit(&request);
}
