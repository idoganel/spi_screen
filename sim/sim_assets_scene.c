#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "asset_anim.h"
#include "ui_assets.h"
#include "sim_assets_scene.h"

typedef struct {
    uint8_t *data, *pixels, *still;
    asset_pack_t pack;
    asset_entry_t entry;
    asset_anim_t decoder;
    uint16_t panel[240U * 240U];
    uint8_t bands[2][ASSET_BAND_BYTES];
    int errors;
} sim_assets_scene_t;
static uint32_t sim_assets_scene_tick;
static uint32_t sim_assets_scene_clock(void) { return sim_assets_scene_tick; }
static uint32_t sim_assets_scene_window_clock(void) { return GetTickCount(); }

static int sim_assets_scene_provide(void *context, uint32_t frame)
{
    sim_assets_scene_t *s = context;
    int ok = asset_anim_decode(&s->decoder, frame, s->pixels, s->entry.frame_bytes) == ASSET_OK;
    if (!ok) { ++s->errors; }
    return ok;
}

static void sim_assets_scene_descriptor(lv_image_dsc_t *d, const asset_entry_t *e, const uint8_t *pixels)
{
    memset(d, 0, sizeof(*d));
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = e->format == ASSET_RGB565A8 ? LV_COLOR_FORMAT_RGB565A8 : LV_COLOR_FORMAT_RGB565;
    d->header.w = e->width; d->header.h = e->height; d->header.stride = e->width * 2;
    d->data_size = e->frame_bytes; d->data = pixels;
}

static void sim_assets_scene_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    sim_assets_scene_t *s = lv_display_get_user_data(display);
    uint32_t stride = lv_display_get_buf_active(display)->header.stride;
    int swapped = lv_display_get_color_format(display) == LV_COLOR_FORMAT_RGB565_SWAPPED;
    for (int32_t y = area->y1; y <= area->y2; ++y) {
        for (int32_t x = area->x1; x <= area->x2; ++x) {
            const uint8_t *p = pixels + (uint32_t)(y - area->y1) * stride + (uint32_t)(x - area->x1) * 2;
            s->panel[(uint32_t)y * 240 + (uint32_t)x] = swapped ?
                (uint16_t)(((uint16_t)p[0] << 8) | p[1]) : (uint16_t)(((uint16_t)p[1] << 8) | p[0]);
        }
    }
    lv_display_flush_ready(display);
}

static int sim_assets_scene_bmp(sim_assets_scene_t *s, const char *path)
{
    uint8_t header[54] = {0}, row[720];
    header[0] = 'B'; header[1] = 'M'; header[26] = 1; header[28] = 24;
    asset_write_u32(header + 2, 54 + 240U * 240U * 3U);
    asset_write_u32(header + 10, 54); asset_write_u32(header + 14, 40);
    asset_write_u32(header + 18, 240); asset_write_u32(header + 22, 240);
    FILE *file = fopen(path, "wb");
    if (!file) { return 0; }
    int ok = fwrite(header, 1, sizeof(header), file) == sizeof(header);
    for (unsigned y = 240; y && ok; --y) {
        for (unsigned x = 0; x < 240; ++x) {
            uint16_t c = s->panel[(y - 1) * 240 + x];
            row[x * 3] = (uint8_t)((c & 31) * 255 / 31);
            row[x * 3 + 1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            row[x * 3 + 2] = (uint8_t)((c >> 11) * 255 / 31);
        }
        ok = fwrite(row, 1, sizeof(row), file) == sizeof(row);
    }
    if (fclose(file)) { ok = 0; }
    return ok;
}

static int sim_assets_scene_load(sim_assets_scene_t *s, const char *path, const char *id,
                                  ui_assets_source_t *source)
{
    FILE *file = fopen(path, "rb");
    if (!file) { return 0; }
    int ok = !fseek(file, 0, SEEK_END);
    long size = ok ? ftell(file) : -1;
    ok = size >= 32 && (unsigned long)size <= ASSET_MAX_BYTES && !fseek(file, 0, SEEK_SET);
    if (ok) { s->data = malloc((size_t)size); ok = s->data != NULL; }
    if (ok) { ok = fread(s->data, 1, (size_t)size, file) == (size_t)size; }
    fclose(file);
    if (!ok || asset_pack_open(&s->pack, s->data, (size_t)size)) { return 0; }
    int found = 0;
    asset_entry_t e;
    for (uint32_t i = 0; i < s->pack.count; ++i) {
        asset_pack_entry(&s->pack, i, &e);
        if ((id ? !strcmp(id, e.name) : e.type == ASSET_ANIM) && (e.type == ASSET_ANIM || e.type == ASSET_IMAGE)) {
            s->entry = e; found = 1; break;
        }
    }
    if (!found) { return 0; }
    s->pixels = malloc(s->entry.frame_bytes);
    if (!s->pixels) { return 0; }
    asset_anim_begin(&s->decoder, &s->entry);
    source->id = s->entry.name; source->frames = s->entry.frames;
    source->fps_num = s->entry.fps_num; source->fps_den = s->entry.fps_den;
    source->provide = sim_assets_scene_provide; source->context = s;
    sim_assets_scene_descriptor(&source->animation, &s->entry, s->pixels);
    for (uint32_t i = 0; i < s->pack.count; ++i) {
        asset_pack_entry(&s->pack, i, &e);
        if (e.type != ASSET_IMAGE) { continue; }
        s->still = malloc(e.frame_bytes);
        asset_anim_t decoder;
        asset_anim_begin(&decoder, &e);
        if (!s->still || asset_anim_decode(&decoder, 0, s->still, e.frame_bytes)) { return 0; }
        sim_assets_scene_descriptor(&source->image, &e, s->still);
        break;
    }
    return 1;
}

int sim_assets_scene_main(int argc, char **argv)
{
    int selected = 0, headless = 0, bench = 0, swapped = 0;
    const char *path = NULL, *id = NULL, *output = NULL;
    uint32_t count = 0;
    for (int i = 1; i + 1 < argc; ++i) {
        if (!strcmp(argv[i], "--scene") && !strcmp(argv[i + 1], "assets")) { selected = 1; }
    }
    if (!selected) { return -1; }
    for (int i = 1; i < argc; ++i) {
        const char *key = argv[i];
        if (++i == argc) { return 2; }
        const char *value = argv[i];
        if (!strcmp(key, "--scene") && !strcmp(value, "assets")) { continue; }
        if (!strcmp(key, "--pack")) { path = value; }
        else if (!strcmp(key, "--anim")) { id = value; }
        else if (!strcmp(key, "--format")) {
            if (!strcmp(value, "rgb565s")) { swapped = 1; }
            else if (strcmp(value, "rgb565")) { return 2; }
        } else if (!strcmp(key, "--dump") || !strcmp(key, "--bench")) {
            char *end;
            unsigned long n = strtoul(value, &end, 10);
            if (*value < '0' || *value > '9' || *end || n > 600000) { return 2; }
            count = (uint32_t)n; headless = 1; bench = !strcmp(key, "--bench");
            if (bench && !count) { return 2; }
            if (!bench) { if (++i == argc) { return 2; } output = argv[i]; }
        } else { return 2; }
    }
    if (!path) { fprintf(stderr, "--scene assets requires --pack file\n"); return 2; }
    sim_assets_scene_t *s = calloc(1, sizeof(*s));
    if (!s) { return 1; }
    ui_assets_source_t source = {0};
    int ok = sim_assets_scene_load(s, path, id, &source);
    lv_display_t *display = NULL;
    if (ok) {
        lv_init();
        lv_tick_set_cb(headless ? sim_assets_scene_clock : sim_assets_scene_window_clock);
        display = headless ? lv_display_create(240, 240) :
            lv_windows_create_display(L"Assets", 240, 240, 200, true, true);
        ok = display != NULL;
    }
    if (ok) {
        lv_lock();
        if (headless) {
            lv_display_set_color_format(display, swapped ? LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565);
            lv_display_set_buffers(display, s->bands[0], s->bands[1], sizeof(s->bands[0]), LV_DISPLAY_RENDER_MODE_PARTIAL);
            lv_display_set_user_data(display, s);
            lv_display_set_flush_cb(display, sim_assets_scene_flush);
        }
        lv_sysmon_hide_performance(display); lv_sysmon_performance_pause(display);
        lv_sysmon_hide_memory(display);
        ok = ui_assets_create(display, &source) == 0;
        lv_unlock();
    }
    if (ok && headless) {
        LARGE_INTEGER frequency, start, end;
        QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&start);
        uint32_t end_ms = bench ? count * 16 : count;
        for (uint32_t ms = 0; ; ms += 16) {
            sim_assets_scene_tick = ms > end_ms ? end_ms : ms;
            lv_timer_handler(); lv_refr_now(display);
            if (sim_assets_scene_tick == end_ms) { break; }
        }
        QueryPerformanceCounter(&end);
        if (output) { ok = sim_assets_scene_bmp(s, output); }
        printf("scene=assets id=%s source=file elapsed_ms=%u host_us=%.2f errors=%d\n", source.id,
            (unsigned)end_ms, (double)(end.QuadPart - start.QuadPart) * 1e6 / (double)frequency.QuadPart, s->errors);
    } else if (ok) {
        while (1) {
            lv_lock();
            if (!lv_display_get_next(NULL)) { display = NULL; lv_unlock(); break; }
            lv_unlock();
            lv_timer_handler(); Sleep(2);
        }
    }
    if (display) { lv_lock(); ui_assets_stop(); lv_display_delete(display); lv_unlock(); }
    if (s->errors) { ok = 0; }
    free(s->data); free(s->pixels); free(s->still); free(s);
    if (!ok) { fprintf(stderr, "Asset scene failed\n"); }
    return ok ? 0 : 1;
}
