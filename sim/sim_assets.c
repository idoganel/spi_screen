#include <windows.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"
#include "asset_video.h"
#include "asset_anim.h"
#include "sim_assets.h"
#include "sim_audio.h"
#include "asset_av.h"

typedef struct {
    uint8_t *pack_data, *pixels;
    asset_pack_t pack;
    asset_entry_t entry;
    asset_video_t video;
    asset_anim_t anim;
    uint8_t band[ASSET_BAND_BYTES];
    uint32_t frame;
    uint16_t capture[240U * 240U];
    lv_display_t *display;
    lv_obj_t *image;
    lv_image_dsc_t descriptor;
    uint8_t draw[ASSET_BAND_BYTES];
    int retain_panel;
    int has_audio;
    asset_entry_t audio_entry;
} sim_asset_t;

static int sim_asset_load(sim_asset_t *state, const char *path, const char *id)
{
    FILE *file = fopen(path, "rb");
    if(file == NULL) return 0;
    int ok = fseek(file, 0, SEEK_END) == 0;
    long bytes = ok ? ftell(file) : -1;
    if(bytes <= 0 || (unsigned long)bytes > ASSET_MAX_BYTES) ok = 0;
    if(ok) ok = fseek(file, 0, SEEK_SET) == 0;
    if(ok) { state->pack_data = malloc((size_t)bytes); ok = state->pack_data != NULL; }
    if(ok) ok = fread(state->pack_data, 1, (size_t)bytes, file) == (size_t)bytes;
    fclose(file);
    if(ok) {
        asset_error_t error = asset_pack_open(&state->pack, state->pack_data, (size_t)bytes);
        if(error != ASSET_OK) { fprintf(stderr, "Pack error: %s\n", asset_error_string(error)); ok = 0; }
    }
    if(ok) ok = asset_pack_find(&state->pack, id, &state->entry) == ASSET_OK;
    if(ok && state->entry.type == ASSET_AUDIO) ok = 0;
    if(ok) state->has_audio = asset_audio_find(&state->pack, &state->entry, &state->audio_entry) == ASSET_OK;
    state->frame = UINT32_MAX;
    if(ok) { state->pixels = calloc(1, state->entry.frame_bytes); ok = state->pixels != NULL; }
    if(ok && state->entry.type == ASSET_VIDEO) asset_video_begin(&state->video, &state->entry);
    else if(ok) asset_anim_begin(&state->anim, &state->entry);
    return ok;
}

static int sim_asset_decode(sim_asset_t *state, uint32_t frame, uint32_t *compressed,
                            uint32_t *wire, uint32_t *skips)
{
    const asset_entry_t *e = &state->entry;
    *compressed = *wire = *skips = 0;
    if(e->type == ASSET_VIDEO) {
        for(uint32_t b = 0; b < 8; ++b) {
            asset_block_t block;
            if(state->has_audio) {
                asset_error_t error = frame == state->frame + 1U ? asset_entry_block(e, frame, b, &block) : asset_av_band(e, frame, b, &block);
                if(error || asset_block_decode(&block, state->band, sizeof(state->band))) return 0;
            } else if(asset_video_next(&state->video, state->band, sizeof(state->band), &block) != ASSET_OK) return 0;
            *compressed += block.size;
            if(block.codec == ASSET_SKIP) ++*skips;
            else {
                *wire += block.raw_size;
                /* Host panel emulation only; firmware sends the band directly. */
                if(state->retain_panel) memcpy(state->pixels + b * ASSET_BAND_BYTES, state->band, block.raw_size);
            }
        }
    }
    else {
        asset_block_t block;
        asset_entry_block(e, frame, 0, &block);
        *compressed = block.size;
        if(block.codec == ASSET_SKIP) ++*skips;
        else *wire = e->width * e->height * 2U;
        if(asset_anim_decode(&state->anim, frame, state->pixels, e->frame_bytes) != ASSET_OK) return 0;
    }
    state->frame = frame;
    return 1;
}

static void sim_asset_capture(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    sim_asset_t *state = lv_display_get_user_data(display);
    uint32_t stride = lv_display_get_buf_active(display)->header.stride;
    for(int32_t y = area->y1; y <= area->y2; ++y) {
        const uint8_t *row = pixels + (uint32_t)(y - area->y1) * stride;
        for(int32_t x = area->x1; x <= area->x2; ++x) {
            uint32_t i = (uint32_t)(x - area->x1) * 2U;
            state->capture[(uint32_t)y * 240U + (uint32_t)x] = (uint16_t)(row[i] | ((uint16_t)row[i + 1U] << 8));
        }
    }
    lv_display_flush_ready(display);
}

static int sim_asset_scene(sim_asset_t *state, int window)
{
    const asset_entry_t *e = &state->entry;
    state->display = window ? lv_windows_create_display(L"Asset animation", 240, 240, 200, true, true) :
                             lv_display_create(240, 240);
    if(state->display == NULL) return 0;
    lv_lock();
    if(!window) {
        lv_display_set_color_format(state->display, LV_COLOR_FORMAT_RGB565);
        lv_display_set_buffers_with_stride(state->display, state->draw, NULL, sizeof(state->draw), 480,
                                           LV_DISPLAY_RENDER_MODE_PARTIAL);
        lv_display_set_user_data(state->display, state);
        lv_display_set_flush_cb(state->display, sim_asset_capture);
    }
    lv_sysmon_hide_performance(state->display);
    lv_sysmon_hide_memory(state->display);
    lv_sysmon_performance_pause(state->display);
    lv_obj_t *screen = lv_display_get_screen_active(state->display);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101b27), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);
    state->descriptor.header.magic = LV_IMAGE_HEADER_MAGIC;
    state->descriptor.header.cf = e->format == ASSET_RGB565A8 ? LV_COLOR_FORMAT_RGB565A8 : LV_COLOR_FORMAT_RGB565;
    state->descriptor.header.w = e->width;
    state->descriptor.header.h = e->height;
    state->descriptor.header.stride = e->width * 2U;
    state->descriptor.data_size = e->frame_bytes;
    state->descriptor.data = state->pixels;
    state->image = lv_image_create(screen);
    lv_image_set_src(state->image, &state->descriptor);
    lv_obj_center(state->image);
    lv_unlock();
    return 1;
}

static int sim_asset_bmp(sim_asset_t *state, const char *path)
{
    if(state->entry.type == ASSET_VIDEO) {
        for(uint32_t i = 0; i < 240U * 240U; ++i)
            state->capture[i] = (uint16_t)(((uint16_t)state->pixels[2U * i] << 8) | state->pixels[2U * i + 1U]);
    }
    else {
        if(!sim_asset_scene(state, 0)) return 0;
        lv_refr_now(state->display);
        lv_display_delete(state->display);
        state->display = NULL;
    }
    uint8_t header[54] = {0}, row[240U * 3U];
    header[0] = 'B'; header[1] = 'M'; header[26] = 1; header[28] = 24;
    asset_write_u32(header + 2, 54U + 240U * 240U * 3U);
    asset_write_u32(header + 10, 54);
    asset_write_u32(header + 14, 40);
    asset_write_u32(header + 18, 240);
    asset_write_u32(header + 22, 240);
    FILE *file = fopen(path, "wb");
    if(file == NULL) return 0;
    int ok = fwrite(header, 1, sizeof(header), file) == sizeof(header);
    for(uint32_t y = 240; y > 0 && ok; --y) {
        for(uint32_t x = 0; x < 240; ++x) {
            uint16_t c = state->capture[(y - 1U) * 240U + x];
            row[x * 3U] = (uint8_t)((c & 31U) * 255U / 31U);
            row[x * 3U + 1U] = (uint8_t)(((c >> 5) & 63U) * 255U / 63U);
            row[x * 3U + 2U] = (uint8_t)((c >> 11) * 255U / 31U);
        }
        ok = fwrite(row, 1, sizeof(row), file) == sizeof(row);
    }
    if(fclose(file) != 0) ok = 0;
    return ok;
}

/* Native video window deliberately bypasses LVGL and presents panel pixels. */
static LRESULT CALLBACK sim_asset_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if(message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static int sim_asset_window(sim_asset_t *state)
{
    int video = state->entry.type == ASSET_VIDEO;
    HWND hwnd = NULL;
    uint32_t *screen = NULL;
    BITMAPINFO bitmap = {0};
    if(video) {
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = sim_asset_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"SpiAssetVideo";
        if(!RegisterClassW(&wc)) return 0;
        RECT rect = {0, 0, 480, 480};
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
        hwnd = CreateWindowW(wc.lpszClassName, L"Asset video (direct panel)", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                             NULL, NULL, wc.hInstance, NULL);
        if(hwnd == NULL) return 0;
        screen = malloc(240U * 240U * sizeof(*screen));
        if(screen == NULL) { DestroyWindow(hwnd); return 0; }
        bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth = 240;
        bitmap.bmiHeader.biHeight = -240;
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
    }
    else if(!sim_asset_scene(state, 1)) return 0;
    ULONGLONG start = GetTickCount64();
    sim_audio_t *audio = state->has_audio ? sim_audio_start(&state->audio_entry) : NULL;
    if(state->has_audio && !audio) { if(hwnd) DestroyWindow(hwnd); free(screen); return 0; }
    asset_av_t av = {0};
    if(audio) asset_av_begin(&av, state->audio_entry.width, state->entry.fps_num, state->entry.fps_den);
    uint64_t shown = UINT64_MAX;
    int ok = 1, running = 1;
    while(running) {
        if(video) {
            MSG message;
            while(PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
                if(message.message == WM_QUIT) running = 0;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if(!running) break;
        }
        lv_lock();
        if(!video && lv_display_get_next(NULL) == NULL) { lv_unlock(); break; }
        uint64_t due = state->entry.type == ASSET_IMAGE ? 0 :
            (GetTickCount64() - start) * state->entry.fps_num / (1000ULL * state->entry.fps_den);
        uint64_t previous = shown;
        if(audio) {
            uint32_t samples = sim_audio_position(audio);
            if(sim_audio_failed(audio)) { ok = 0; lv_unlock(); break; }
            if(samples >= asset_audio_position(&state->audio_entry, state->entry.frames)) { lv_unlock(); break; }
            uint32_t next = shown == UINT64_MAX ? 0 : (uint32_t)shown + 1U;
            int32_t target = asset_av_due(&av, next, state->entry.frames, samples);
            if(target < 0) { lv_unlock(); Sleep(1); continue; }
            shown = target == 0 ? UINT64_MAX : (uint64_t)target - 1U;
            due = (uint32_t)target;
        }
        /* Preserve every inter-frame dependency, even after a slow host repaint. */
        while(shown == UINT64_MAX || shown < due) {
            uint64_t next = shown == UINT64_MAX ? 0 : shown + 1;
            uint32_t f = (uint32_t)(next % state->entry.frames);
            if(f == 0 && video) asset_video_begin(&state->video, &state->entry);
            uint32_t bytes, wire, skips;
            if(!sim_asset_decode(state, f, &bytes, &wire, &skips)) { ok = running = 0; break; }
            shown = next;
        }
        if(!video && shown != previous) lv_obj_invalidate(state->image);
        lv_unlock();
        if(video && ok) {
            for(uint32_t i = 0; i < 240U * 240U; ++i) {
                uint32_t c = ((uint32_t)state->pixels[2U * i] << 8) | state->pixels[2U * i + 1U];
                screen[i] = ((c >> 11) * 255U / 31U << 16) |
                            (((c >> 5) & 63U) * 255U / 63U << 8) | (c & 31U) * 255U / 31U;
            }
            HDC dc = GetDC(hwnd);
            RECT rect;
            GetClientRect(hwnd, &rect);
            StretchDIBits(dc, 0, 0, rect.right, rect.bottom, 0, 0, 240, 240, screen, &bitmap, DIB_RGB_COLORS, SRCCOPY);
            ReleaseDC(hwnd, dc);
            if(audio) asset_av_present(&av, state->frame, sim_audio_position(audio));
        }
        else lv_timer_handler();
        Sleep(2);
    }
    if(audio) {
        sim_audio_stop(audio);
        printf("AV waveOut presented=%u late=%u dropped=%u offset_us=%lld/%lld/%lld\n", av.presented, av.late, av.dropped,
            (long long)av.offset_min_us, (long long)(av.presented ? av.offset_sum_us / av.presented : 0), (long long)av.offset_max_us);
    }
    if(video) { if(IsWindow(hwnd)) DestroyWindow(hwnd); free(screen); }
    else if(!ok) {
        lv_lock();
        if(lv_display_get_next(NULL) != NULL) lv_display_delete(state->display);
        lv_unlock();
    }
    return ok;
}

int sim_assets_main(int argc, char **argv)
{
    if(argc < 2 || strcmp(argv[1], "--pack") != 0) return -1;
    if(argc < 5 || (strcmp(argv[3], "--play") != 0 && strcmp(argv[3], "--bench-play") != 0)) return 2;
    int bench = strcmp(argv[3], "--bench-play") == 0;
    uint32_t dump = 0;
    const char *output = NULL;
    if(argc == 8 && !bench && strcmp(argv[5], "--dump-frame") == 0) {
        char *end;
        errno = 0;
        unsigned long n = strtoul(argv[6], &end, 10);
        if(argv[6][0] < '0' || argv[6][0] > '9' || *end || errno) return 2;
        dump = (uint32_t)n;
        output = argv[7];
    }
    else if(argc != 5) return 2;
    sim_asset_t *state = calloc(1, sizeof(*state));
    if(state == NULL) return 1;
    state->retain_panel = !bench;
    int ok = sim_asset_load(state, argv[2], argv[4]);
    if(ok && output != NULL && dump >= state->entry.frames) ok = 0;
    if(ok) {
        lv_init();
        if(!bench && output == NULL) ok = sim_asset_window(state);
        else {
            LARGE_INTEGER frequency;
            QueryPerformanceFrequency(&frequency);
            double sum = 0, minimum = 1e30, maximum = 0, projected = 0;
            uint64_t compressed = 0, skips = 0, wire_total = 0;
            uint32_t largest = 0;
            uint32_t frames = output == NULL ? state->entry.frames : dump + 1U;
            asset_audio_t audio_decoder;
            asset_av_t av = {0};
            int16_t audio_pcm[512];
            double audio_sum = 0, audio_max = 0, virtual_us = 0;
            uint32_t audio_samples = 0;
            if(state->has_audio) {
                asset_audio_begin(&audio_decoder, &state->audio_entry, 0);
                asset_av_begin(&av, state->audio_entry.width, state->entry.fps_num, state->entry.fps_den);
            }
            for(uint32_t f = 0; f < frames && ok; ++f) {
                if(state->has_audio && bench) {
                    uint32_t position = (uint32_t)(virtual_us * state->audio_entry.width / 1e6);
                    int32_t target = asset_av_due(&av, f, frames, position);
                    if(target < 0) { virtual_us = (double)asset_av_sample(&av, f) * 1e6 / av.rate; }
                    else f = (uint32_t)target;
                }
                LARGE_INTEGER begin, end;
                uint32_t bytes, wire, skip;
                QueryPerformanceCounter(&begin);
                ok = sim_asset_decode(state, f, &bytes, &wire, &skip);
                QueryPerformanceCounter(&end);
                double us = (double)(end.QuadPart - begin.QuadPart) * 1e6 / (double)frequency.QuadPart;
                if(us < minimum) minimum = us;
                if(us > maximum) maximum = us;
                sum += us;
                compressed += bytes;
                wire_total += wire;
                skips += skip;
                if(bytes > largest) largest = bytes;
                double spi = wire / 4.48; /* bytes / (bytes per microsecond) */
                projected += us > spi ? us : spi;
                if(state->has_audio && bench) {
                    QueryPerformanceCounter(&begin);
                    uint32_t end_sample = asset_audio_position(&state->audio_entry, f + 1U);
                    while(audio_samples < end_sample) {
                        uint32_t n = end_sample - audio_samples;
                        if(n > 256) n = 256;
                        uint32_t read = asset_audio_read(&audio_decoder, audio_pcm, n);
                        if(read != n) { ok = 0; break; }
                        audio_samples += read;
                    }
                    QueryPerformanceCounter(&end);
                    double audio_us = (double)(end.QuadPart - begin.QuadPart) * 1e6 / (double)frequency.QuadPart;
                    audio_sum += audio_us;
                    if(audio_us > audio_max) audio_max = audio_us;
                    virtual_us += (us + audio_us) > spi ? (us + audio_us) : spi;
                    asset_av_present(&av, f, (uint32_t)(virtual_us * av.rate / 1e6));
                }
            }
            if(ok && output != NULL) ok = sim_asset_bmp(state, output);
            if(ok && bench) {
                double fps = projected > 0 ? 1e6 * frames / projected : 0;
                printf("%s frames=%u decode_us min=%.2f avg=%.2f max=%.2f compressed_avg=%.2f "
                       "compressed_max=%u skip_pct=%.2f wire_bytes=%llu projected_board_fps=%.2f\n",
                       state->entry.name, (unsigned)frames, minimum, sum / frames, maximum,
                       (double)compressed / frames, (unsigned)largest,
                       100.0 * (double)skips / ((double)frames * state->entry.blocks_per_frame),
                       (unsigned long long)wire_total, fps);
                printf("Host decode us != M33 decode us. Projection uses host decode as an optimistic estimate; "
                       "max(decode, non-SKIP SPI at 4.48 MB/s), ideal overlap, uncapped by source fps. "
                       "ANIM wire cost assumes only its bounding rectangle; LVGL blending/redraw excluded.\n");
                if(state->has_audio) printf("AV simulated audio_decode_us_avg=%.2f max=%.2f offset_us_min/avg/max=%lld/%lld/%lld late=%u dropped=%u presented=%u rate=%u channels=%u codec=%u\n",
                    audio_sum / frames, audio_max, (long long)av.offset_min_us,
                    (long long)(av.presented ? av.offset_sum_us / av.presented : 0), (long long)av.offset_max_us,
                    av.late, av.dropped, av.presented, av.rate, state->audio_entry.height, state->audio_entry.format);
            }
        }
    }
    if(!ok) fprintf(stderr, "Asset playback failed\n");
    free(state->pack_data);
    free(state->pixels);
    free(state);
    return ok ? 0 : 1;
}
