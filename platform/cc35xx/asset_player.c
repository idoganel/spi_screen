#include "asset_pack.h"
#include "st7789.h"
#if CC35_LED
#include "led_strip.h"

typedef struct {
    uint16_t r, g, b;
} asset_player_sum_t;

typedef struct {
    uint32_t colors[LED_STRIP_COUNT];
    asset_player_sum_t halves[4][2];
} asset_player_ambient_t;

/* First sample and stride of each 4 x 4 grid in screen coordinates.
 * Rays at 22.5 degrees hit 120*tan(22.5) ~= 50 px from an edge midpoint.
 * Use 20 px depth, 32 px along an edge, 20 x 20 at the corners. The
 * bottom samples end at y=237 so even those grids fit in band 6. */
static const struct {
    uint8_t x, y, dx, dy;
    uint8_t split; /* 1..4 for grids straddling bands 1/2 or 4/5, else 0. */
} asset_player_grid[] = {
    {108,   2, 8, 5, 0}, {158,   2, 8, 5, 0}, {222,   2, 5, 5, 0}, {222,  58, 5, 8, 1},
    {222, 108, 5, 8, 0}, {222, 158, 5, 8, 2}, {222, 222, 5, 5, 0}, {158, 222, 8, 5, 0},
    {108, 222, 8, 5, 0}, { 58, 222, 8, 5, 0}, {  2, 222, 5, 5, 0}, {  2, 158, 5, 8, 3},
    {  2, 108, 5, 8, 0}, {  2,  58, 5, 8, 4}, {  2,   2, 5, 5, 0}, { 58,   2, 8, 5, 0}
};
_Static_assert(sizeof(asset_player_grid) / sizeof(asset_player_grid[0]) == LED_STRIP_COUNT &&
               ASSET_BAND_ROWS == 34u, "Recompute the ring grids and split rows for this geometry");

static void asset_player_ambient(asset_player_ambient_t *ambient, unsigned band,
                                 const uint8_t *pixels, st7789_order_t order)
{
    const unsigned hi = order == ST7789_ORDER_NATIVE ? 1u : 0u;
    const unsigned lo = 1u - hi;
    unsigned first = band * ASSET_BAND_ROWS;
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        unsigned y = asset_player_grid[i].y, dy = asset_player_grid[i].dy;
        if (y >= first + ASSET_BAND_ROWS || y + 3u * dy < first) { continue; }
        unsigned split = asset_player_grid[i].split;
        unsigned half = y < first;
        if (half) { y += 2u * dy; }
        unsigned x = asset_player_grid[i].x, dx = asset_player_grid[i].dx;
        unsigned r = 0, g = 0, b = 0;
        for (unsigned j = 0; j < (split ? 2u : 4u); ++j, y += dy) {
            const uint8_t *row = pixels + 2u * ((y - first) * 240u + x);
            for (unsigned k = 0; k < 4u; ++k) {
                unsigned offset = 2u * k * dx;
                unsigned pixel = ((unsigned)row[offset + hi] << 8) | row[offset + lo];
                r += pixel >> 11;
                g += (pixel >> 5) & 63u;
                b += pixel & 31u;
            }
        }
        /* Either half can be skipped independently. Keep raw 565 sums
         * so repeated partial updates never feed back a rounded mean. */
        if (split) {
            asset_player_sum_t *pair = ambient->halves[split - 1u];
            pair[half] = (asset_player_sum_t){(uint16_t)r, (uint16_t)g, (uint16_t)b};
            r += pair[1u - half].r;
            g += pair[1u - half].g;
            b += pair[1u - half].b;
        }
        r = (r * 255u + 16u * 31u / 2) / (16u * 31u);
        g = (g * 255u + 16u * 63u / 2) / (16u * 63u);
        b = (b * 255u + 16u * 31u / 2) / (16u * 31u);
        ambient->colors[i] = (r << 16) | (g << 8) | b;
    }
}

void asset_player_publish_ambient(const void *context)
{
    const asset_player_ambient_t *ambient = context;
    if (ambient) { led_strip_ambient(ambient->colors); }
}
#endif

static int asset_player_send(void *context, unsigned band, const void *pixels, uint32_t bytes)
{
    (void)context;
#if CC35_VIDEO_XFER == 1
    const st7789_order_t order = ST7789_ORDER_NATIVE;
#else
    const st7789_order_t order = ST7789_ORDER_WIRE;
#endif
    int error = st7789_set_window(0, (uint16_t)(band * ASSET_BAND_ROWS), 240,
        (uint16_t)(band == 7 ? 2 : ASSET_BAND_ROWS)) ||
        st7789_write_async(pixels, bytes / 2, order);
#if CC35_LED
    /* Both players share this callback. The LCD test has no play context.
     * Read the immutable band while the LCD DMA is in flight. */
    if (!error && context && band < 7u && bytes == ASSET_BAND_BYTES) {
        asset_player_ambient(context, band, pixels, order);
    }
#endif
    return error;
}

#ifndef ASSET_PLAYER_AMBIENT_TEST
#include "asset_player.h"
#include "play_stop.h"
#include "asset_runtime.h"
#include "asset_retain.h"
#include "asset_flash_store.h"
#if CC35_XFLASH
#include "asset_xflash.h"
#endif
#if CC35_FLASH_RADIO_TEST
#include "flash_stress.h"
#endif
#include "asset_video.h"
#include "asset_anim.h"
#include "asset_playback.h"
#include "asset_audio.h"
#include "av_player.h"
#include "bringup.h"
#include "lcd_buffers.h"
#include "lvport.h"
#include "prof.h"
#include "idle.h"
#include "sys_metrics.h"
#include "sys_stats.h"
#include "ui_assets.h"
#include "video_prefetch.h"
#include "video_profile.h"
#if CC35_WIFI
#include "asset_service.h"
#endif
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <FreeRTOS.h>
#include <task.h>

#define ASSET_FRAME_CAPACITY (120U * 120U * 3U)
#define ASSET_LOAD_MAX_BAUD 4000000U
/* Leave room for the xflash fields and the play statistics at full counter widths. */
static char asset_player_play_text[1024] __attribute__((section(".internalRAM.bss.assets")));
extern const uint8_t asset_flash_begin[], asset_flash_end[];
/* Both PSRAM objects live in NOINIT linker sections (cc35xx_freertos.cmd): the C
 * runtime must never clear them or a soft reset would lose the retained pack.
 * The header sits first, the pack bytes follow it. */
static uint8_t asset_player_retain[ASSET_RETAIN_HEADER_BYTES]
    __attribute__((section(".asset_psram_hdr"), aligned(32)));
static uint8_t asset_player_psram[ASSET_PSRAM_CAPACITY]
    __attribute__((section(".asset_psram"), aligned(32)));
_Static_assert(ASSET_RETAIN_HEADER_BYTES == ASSET_PSRAM_HEADER_BYTES,
    "linker script and fw_audit.py place a 64-byte header ahead of the pack");
static uint8_t asset_player_pixels[ASSET_FRAME_CAPACITY]
    __attribute__((section(".internalRAM.bss.assets"), aligned(32)));
static uint8_t asset_player_still[ASSET_FRAME_CAPACITY]
    __attribute__((section(".internalRAM.bss.assets"), aligned(32)));
static asset_wire_t asset_player_wire __attribute__((section(".internalRAM.bss.assets")));
static uint8_t asset_player_input[512] __attribute__((section(".internalRAM.bss.assets")));
/* ASSET DONE is replayed for a retransmitted final chunk, so it outlives the receive loop;
 * DMEM keeps it out of DTCM and off the 4 KiB console stack. */
static char asset_player_done[256] __attribute__((section(".internalRAM.bss.assets")));
static asset_pack_t asset_player_flash, asset_player_ram, asset_player_stored;
static asset_entry_t asset_player_animation;
static asset_anim_t asset_player_decoder;
static int asset_player_initialized, asset_player_in_ram;
static char asset_player_id[32];
static uint32_t asset_player_anim_errors;
/* sequence: upload number of the pack now valid in PSRAM (0 = none); restored: that
 * pack came back from the retained header at boot; next: number the running upload
 * will commit with. */
static uint32_t asset_player_sequence, asset_player_next_sequence;
static int asset_player_restored;
static _Atomic int asset_player_reset_queued;
static uint32_t asset_player_reset_at;

const char *asset_player_source(void)
{
    switch (asset_store_source(asset_player_in_ram && asset_player_ram.count, asset_player_stored.count != 0)) {
    case ASSET_SOURCE_PSRAM: return "psram";
    case ASSET_SOURCE_STORE: return "store";
    default: return "builtin";
    }
}

/* What LIST/PLAY report: the xflash store when selected, else the mapped pack's source. */
static const char *asset_player_source_name(void)
{
#if CC35_XFLASH
    if (asset_xflash_selected()) { return "xflash"; }
#endif
    return asset_player_source();
}

/* Drop the PSRAM pack from use. The retained header is handled separately. */
static void asset_player_psram_unuse(void)
{
    memset(&asset_player_ram, 0, sizeof(asset_player_ram));
    memset(&asset_player_stored, 0, sizeof(asset_player_stored));
    asset_player_in_ram = 0;
    asset_player_id[0] = 0;
    asset_player_restored = 0;
    asset_player_sequence = 0;
}

/* Every PSRAM writer (UART load, HTTP upload, flash copy) calls this before the
 * first pack byte moves. The flush matters: PSRAM is write-back cached and a reset
 * would otherwise find the old committed header over half-new data. */
static void asset_player_retain_begin(void)
{
    asset_player_psram_unuse();
    asset_player_next_sequence = asset_retain_next_sequence(asset_player_retain);
    asset_retain_begin(asset_player_retain, asset_player_next_sequence);
    cc35_cache_flush();
}

/* Only after full validation succeeded. Pack bytes reach PSRAM before the header
 * that vouches for them, and the header is flushed before returning. */
static void asset_player_retain_commit(const asset_pack_t *pack)
{
    cc35_cache_flush();
    asset_retain_commit(asset_player_retain, pack->size, asset_read_u32(pack->data + 28),
                        asset_player_next_sequence);
    cc35_cache_flush();
    asset_player_sequence = asset_player_next_sequence;
}

static void asset_player_forget(void)
{
    asset_retain_clear(asset_player_retain);
    cc35_cache_flush();
    asset_player_psram_unuse();
}
static asset_pack_t *asset_player_pack(void)
{
    if (!asset_player_initialized) {
        asset_player_initialized = 1;
        asset_error_t error = asset_pack_open(&asset_player_flash, asset_flash_begin,
            (size_t)((uintptr_t)asset_flash_end - (uintptr_t)asset_flash_begin));
        if (error) { cc35_console_write("ASSET ERROR embedded pack invalid\r\n"); }
    }
    return asset_player_in_ram ? &asset_player_ram : asset_player_stored.count ? &asset_player_stored : &asset_player_flash;
}

static uint64_t asset_player_us(uint64_t cycles) { return cycles * 1000000U / prof_hz(); }
static uint32_t asset_player_ms(void) { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }

int asset_player_reset_pending(void) { return asset_player_reset_queued; }
void asset_player_reset_poll(void)
{
    if (asset_player_reset_queued && (uint32_t)(asset_player_ms() - asset_player_reset_at) >= 2000U) { cc35_system_reset(); }
}

const char *asset_player_save_request(unsigned operation)
{
#if CC35_FLASH_RADIO_TEST
    if (flash_stress_running()) { return "flash stress running"; }
#endif
    if (asset_player_reset_queued) { return "reset pending"; }
    asset_store_request_t request = {0};
    request.operation = operation;
    if (operation == ASSET_STORE_SAVE) {
        if (!asset_player_ram.count) { return "no valid retained PSRAM pack"; }
        if (asset_player_ram.size > ASSET_STORE_CAPACITY) {
            cc35_console_write("ASSET SAVE refused reason=pack exceeds store capacity=1310656\r\n");
            return "pack exceeds store capacity=1310656";
        }
        asset_pack_t pack;
        asset_retain_info_t info;
        asset_error_t error;
        if (asset_retain_restore(asset_player_retain, asset_player_psram, sizeof(asset_player_psram), &pack, &info, &error) != ASSET_RETAIN_OK) {
            return "retained pack invalid";
        }
        request.pack = (asset_store_info_t){info.size, info.crc, info.sequence};
    } else if (operation != ASSET_STORE_ERASE) { return "operation"; }
    asset_flash_store_stage(&request);
    asset_player_reset_at = asset_player_ms();
    asset_player_reset_queued = 1;
    cc35_console_write(operation == ASSET_STORE_SAVE ? "ASSET SAVE staged; reset in 2 s\r\n" : "ASSET ERASE staged; reset in 2 s\r\n");
    return NULL;
}

static void asset_player_print_entry(const asset_entry_t *e, const uint32_t codecs[4], uint32_t payload)
{
    char text[320];
    snprintf(text, sizeof(text), "%s type=%s %lux%lu frames=%lu fps=%lu/%lu format=%lu version=%lu packed=%lu raw=%lu payload=%lu skip/lz4/raw/adpcm=%lu/%lu/%lu/%lu\r\n",
        e->name, e->type == ASSET_VIDEO ? "VIDEO" : e->type == ASSET_ANIM ? "ANIM" : e->type == ASSET_AUDIO ? "AUDIO" : "IMAGE",
        (unsigned long)e->width, (unsigned long)e->height, (unsigned long)e->frames,
        (unsigned long)e->fps_num, (unsigned long)e->fps_den, (unsigned long)e->format,
        (unsigned long)e->version, (unsigned long)e->size, (unsigned long)(e->type == ASSET_AUDIO ?
            asset_audio_position(e, e->frames) * e->height * 2U : e->frame_bytes * e->frames),
        (unsigned long)payload, (unsigned long)codecs[0], (unsigned long)codecs[1], (unsigned long)codecs[2], (unsigned long)codecs[3]);
    cc35_console_write(text);
}

#if CC35_XFLASH
/* The pack stays on the external flash: manifest and descriptor tables are read through a
 * window, one entry at a time. Same record format as the mapped sources. */
static int asset_player_list_xflash(void)
{
    asset_xflash_summary_t summary;
    char text[384];
    if (asset_xflash_summary(&summary)) { return -1; }
    snprintf(text, sizeof(text), "ASSET LIST src=xflash restored=0 seq=%lu bytes=%lu entries=%lu psram_base=0x%08lx capacity=%u valid=%u anim_errors=%lu store_capacity=%u ring_bytes=%u xflash_capacity=%lu\r\n",
        (unsigned long)summary.sequence, (unsigned long)summary.size, (unsigned long)summary.count,
        (unsigned long)(uintptr_t)asset_player_psram, ASSET_PSRAM_CAPACITY, asset_player_ram.count != 0,
        (unsigned long)asset_player_anim_errors, ASSET_STORE_CAPACITY, ASSET_STREAM_RING_BYTES, (unsigned long)summary.capacity);
    cc35_console_write(text);
    for (uint32_t i = 0; i < summary.count; ++i) {
        asset_entry_t e;
        uint32_t codecs[4], payload;
        if (asset_xflash_entry_stats(i, &e, codecs, &payload)) { cc35_console_write("ASSET LIST error=xflash_read\r\n"); return -1; }
        asset_player_print_entry(&e, codecs, payload);
    }
    return 0;
}
#endif

static int asset_player_list(void)
{
#if CC35_XFLASH
    if (asset_xflash_selected()) { return asset_player_list_xflash(); }
#endif
    asset_pack_t *pack = asset_player_pack();
    char text[352];
    snprintf(text, sizeof(text), "ASSET LIST src=%s restored=%u seq=%lu bytes=%lu entries=%lu psram_base=0x%08lx capacity=%u valid=%u anim_errors=%lu store_capacity=%u ring_bytes=%u\r\n",
        asset_player_source(), asset_player_restored != 0, (unsigned long)asset_player_sequence,
        (unsigned long)pack->size, (unsigned long)pack->count,
        (unsigned long)(uintptr_t)asset_player_psram, ASSET_PSRAM_CAPACITY,
        asset_player_ram.count != 0, (unsigned long)asset_player_anim_errors, ASSET_STORE_CAPACITY, ASSET_PSRAM_RING_RESERVE);
    cc35_console_write(text);
    for (uint32_t i = 0; i < pack->count; ++i) {
        asset_entry_t e;
        asset_pack_entry(pack, i, &e);
        uint32_t codecs[4] = {0}, payload = 0;
        for (uint32_t f = 0; f < e.frames; ++f) {
            for (uint32_t b = 0; b < e.blocks_per_frame; ++b) {
                asset_block_t block;
                asset_entry_block(&e, f, b, &block);
                ++codecs[block.codec]; payload += block.size;
            }
        }
        asset_player_print_entry(&e, codecs, payload);
    }
    return 0;
}

static int asset_player_copy(void)
{
    (void)asset_player_pack();
    if (!asset_player_flash.count || asset_player_flash.size > sizeof(asset_player_psram)) { return -1; }
    asset_player_retain_begin();
    uint32_t start = prof_cycles();
    memcpy(asset_player_psram, asset_player_flash.data, asset_player_flash.size);
    uint32_t elapsed = prof_cycles() - start;
    asset_error_t error = asset_pack_open(&asset_player_ram, asset_player_psram, asset_player_flash.size);
    if (!error) { asset_player_retain_commit(&asset_player_ram); }
    char text[160];
    uint64_t us = asset_player_us(elapsed);
    snprintf(text, sizeof(text), "ASSET COPY %s bytes=%lu copy_us=%llu MB/s=%lu.%03lu psram_valid=%u\r\n",
        asset_error_string(error), (unsigned long)asset_player_flash.size, (unsigned long long)us,
        (unsigned long)(us ? asset_player_flash.size / us : 0),
        (unsigned long)(us ? (uint64_t)asset_player_flash.size * 1000 / us % 1000 : 0), !error);
    cc35_console_write(text);
    return error ? -1 : 0;
}

static uint32_t asset_player_clock(void *context) { (void)context; return prof_cycles(); }
static int asset_player_wait(void *context) { (void)context; return st7789_wait(); }
#if CC35_VIDEO_XFER == 1
static void asset_player_swap(uint8_t *pixels, uint32_t bytes)
{
    st7789_swap_inplace((uint16_t *)pixels, bytes / 2);
}
#endif

#if CC35_VIDEO_PROFILE
static int asset_player_mem_bench(void)
{
    asset_pack_t *pack = asset_player_pack();
    /* Selecting the built-in pack still leaves the uploaded pack retained. */
    unsigned occupied = asset_player_ram.size;
    if (asset_player_stored.size > occupied) { occupied = asset_player_stored.size; }
    unsigned offset = (occupied + 31u) & ~31u;
    if (!prof_hz() || offset > sizeof(asset_player_psram) - ASSET_BAND_BYTES) {
        cc35_console_write("MEM BENCH ERROR requires prof clock and 16320 free PSRAM bytes\r\n");
        return -1;
    }
    for (uint32_t i = 0; i < pack->count; ++i) {
        asset_entry_t entry;
        if (asset_pack_entry(pack, i, &entry) || entry.type != ASSET_VIDEO) { continue; }
        for (unsigned band = 0; band < 7; ++band) {
            asset_block_t block;
            if (!asset_entry_block(&entry, 0, band, &block) && block.codec == ASSET_LZ4 &&
                block.size <= ASSET_BAND_BYTES && block.raw_size == ASSET_BAND_BYTES) {
                char text[96];
                snprintf(text, sizeof(text), "MEM BENCH sample=%s frame=0 band=%u\r\n", entry.name, band);
                cc35_console_write(text);
                return video_profile_mem(&block, asset_player_psram + offset);
            }
        }
    }
    cc35_console_write("MEM BENCH ERROR no full LZ4 band in mapped pack\r\n");
    return -1;
}
#endif

#if CC35_VIDEO_PROFILE || CC35_VIDEO_XFER
int asset_player_video_command(const char *line)
{
    int operation = 0;
#if CC35_VIDEO_PROFILE
    if (!strcmp(line, "MEM BENCH")) { operation = 1; }
#endif
    if (!strcmp(line, "LCD VIDEO TEST")) { operation = 2; }
#if CC35_VIDEO_XFER == 2
    uint32_t bytes = 0;
    if (!strncmp(line, "LCD HDR32 ", 10)) {
        char *end;
        unsigned long count = strtoul(line + 10, &end, 10);
        if (*end || count < 4 || count > 128 || count % 4) {
            cc35_console_write("LCD HDR32 ERROR expected 4..128 bytes in multiples of 4\r\n");
            return 1;
        }
        bytes = count;
        operation = 3;
    }
#endif
    if (!operation) { return 0; }
    int was_paused = lvport_asset_pause();
    int status = -1;
    if (was_paused >= 0) {
        if (!lcd_buffers_claim(LCD_BUFFERS_BENCH)) {
#if CC35_VIDEO_PROFILE
            if (operation == 1) { status = asset_player_mem_bench(); }
#endif
#if CC35_VIDEO_XFER == 2
            if (operation == 3) { status = st7789_hdr32_probe(bytes, lcd_buffers_get(LCD_BUFFERS_BENCH, 0, 0)); }
#endif
            if (operation == 2) {
                uint8_t *buffer = (uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, CC35_VIDEO_XFER == 1, 0);
                status = 0;
                for (unsigned band = 0; band < 8 && !status; ++band) {
                    unsigned rows = band == 7 ? 2 : ASSET_BAND_ROWS;
                    for (unsigned y = 0; y < rows; ++y) {
                        for (unsigned x = 0; x < 240; ++x) {
                            uint16_t color = st7789_test_pixel(x, y + band * ASSET_BAND_ROWS, 0);
                            buffer[(y * 240 + x) * 2] = (uint8_t)(color >> 8);
                            buffer[(y * 240 + x) * 2 + 1] = (uint8_t)color;
                        }
                    }
#if CC35_VIDEO_XFER == 1
                    asset_player_swap(buffer, rows * 480u);
#endif
                    status = asset_player_send(NULL, band, buffer, rows * 480u) || st7789_wait();
                }
            }
            (void)st7789_wait();
            lcd_buffers_release(LCD_BUFFERS_BENCH);
        }
        lvport_asset_return(was_paused);
    }
    cc35_console_write(status ? "VP1 ERROR\r\n" : "VP1 OK\r\n");
    return 1;
}
#endif

static void asset_player_frame_stats(uint32_t frames, uint32_t *completion, uint32_t stamp_us,
                                     uint32_t work, uint32_t decode, unsigned late)
{
    uint32_t period = frames > 1 ? stamp_us - *completion : 0u;
    /* Work, decode and SPI-wait cycles can under-read if erase masks IRQs inside a frame. */
    sys_stats_video(prof_cycles_to_us(work), prof_cycles_to_us(decode), late, 0, stamp_us, period);
    *completion = stamp_us;
}

#if CC35_PLAY_STOP
#define PLAY_INTERRUPT_FMT " interrupted=%u%s"
#define PLAY_INTERRUPT_ARGS , interrupt[0] != '\0', interrupt
#else
#define PLAY_INTERRUPT_FMT ""
#define PLAY_INTERRUPT_ARGS
#endif
static int asset_player_play(const char *id, uint32_t loops, bool noaudio)
{
    asset_entry_t e;
#if CC35_PLAY_STOP
    const char *interrupt = "";
#endif
#if CC35_XFLASH
    /* The pack stays on the external flash and frames stream through the PSRAM ring. */
    /* DMEM state owned by asset_xflash.c: the console task stack is only 4 KiB. */
    asset_xflash_play_t *const xplay = asset_xflash_play_state();
    const int stream = asset_xflash_selected();
#else
    const int stream = 0;
#endif
    if (!prof_hz()) { return -1; }
#if CC35_XFLASH
    if (stream) {
        if (asset_xflash_play_find(id, &e, xplay, noaudio)) { return -1; }
    } else
#endif
    if (asset_pack_find(asset_player_pack(), id, &e) || e.type != ASSET_VIDEO) { return -1; }
    if (lcd_buffers_claim(LCD_BUFFERS_BENCH)) { return -1; }
#if CC35_XFLASH
    /* Prefill before any clock starts: the ring is full before the first frame, and its
     * time is reported separately instead of counting as a late first frame. */
    if (stream && asset_xflash_play_begin(xplay, loops)) {
        lcd_buffers_release(LCD_BUFFERS_BENCH);
        return -1;
    }
#endif
    uint64_t decode = 0, wait = 0, clock = 0, decoded = 0, sent = 0, compressed = 0;
    uint32_t maximum = 0, frames = 0, late = 0, errors = 0, previous = prof_cycles();
    uint32_t completion = previous;
    uint32_t start_tick = (uint32_t)xTaskGetTickCount(), idle = cc35_idle_ticks();
    asset_pipeline_t pipeline;
    asset_pipeline_begin(&pipeline);
#if CC35_LED
    asset_player_ambient_t ambient = {0};
#endif
    asset_playback_io_t io = {
        .buffers = {(uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, CC35_VIDEO_XFER == 1, 0),
                    (uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, CC35_VIDEO_XFER == 1, 1)},
        .clock = asset_player_clock, .wait = asset_player_wait, .send = asset_player_send,
#if CC35_LED
        .context = led_strip_wants_ambient() ? &ambient : NULL,
#endif
#if CC35_VIDEO_XFER == 1
        .swap = asset_player_swap,
#endif
#if CC35_VIDEO_PREFETCH
        .prepare = video_prefetch_prepare, .finish = video_prefetch_finish,
#endif
    };
#if CC35_VIDEO_PREFETCH
    video_prefetch_begin(stream ? NULL : asset_player_psram, stream ? 0 :
        asset_player_in_ram ? asset_player_ram.size : asset_player_stored.size);
#endif
#if CC35_VIDEO_PROFILE
    video_profile_begin();
#endif
#if CC35_VIDEO_XFER == 2
    cc35_console_write("ASSET XFER hdr32=probe-only effective=host8\r\n");
#endif
    asset_entry_t audio;
    if (!noaudio && !stream && !asset_audio_find(asset_player_pack(), &e, &audio)) {
        int result = av_player_play(&e, &audio, loops, &io, asset_player_play_text,
                                     sizeof(asset_player_play_text));
#if CC35_VIDEO_PROFILE
        video_profile_report();
#endif
#if CC35_VIDEO_PREFETCH
        video_prefetch_report();
#endif
        lcd_buffers_release(LCD_BUFFERS_BENCH);
        return result;
    }
    sys_stats_play_begin();
    uint32_t latency_us = 0;
    for (uint32_t loop = 0; loop < loops && !errors; ++loop) {
        asset_video_t video;
        asset_video_begin(&video, &e);
        for (uint32_t f = 0; f < e.frames && !errors; ++f) {
#if CC35_WIFI
            /* Yield pack ownership at a frame boundary before an HTTP upload. */
#if CC35_PLAY_STOP
            if (asset_service_stop_requested()) { interrupt = " reason=stop"; goto playback_done; }
#endif
            if (asset_service_upload_pending()) {
#if CC35_PLAY_STOP
                interrupt = " reason=upload";
#endif
                goto playback_done;
            }
#endif
            uint32_t frame_start_us = sys_stats_now_us();
            uint32_t frame_start = prof_cycles();
#if CC35_XFLASH
            asset_entry_t view;
            if (stream) {
                /* Waits for the producer when the ring is empty (counted as an underrun and
                 * included in this frame's time); never skips, SKIP bands need the frame before. */
                if (asset_xflash_play_next(xplay, &view)) { ++errors; break; }
                asset_video_begin(&video, &view);
            }
#endif
            asset_playback_frame_t stats;
            if (asset_playback_frame(&video, &pipeline, &io, &stats)) { ++errors; }
            uint32_t done_us = sys_stats_now_us();
#if CC35_XFLASH
            if (stream) { asset_xflash_play_release(); }
#endif
            wait += stats.wait; decode += stats.decode;
            compressed += stats.compressed; decoded += stats.decoded; sent += stats.sent;
            if (stats.decode > maximum) { maximum = stats.decode; }
            if (errors) { break; }
#if CC35_LED
            /* Renew the last edge colours even on an all-SKIP frame. */
            asset_player_publish_ambient(io.context);
#endif
            ++frames;
            uint32_t stamp_us = sys_video_frame_stamp(frame_start_us, done_us, stats.sent != 0, &latency_us);
            uint32_t now = prof_cycles();
            clock += (uint32_t)(now - previous); previous = now;
            uint64_t deadline = asset_frame_deadline(frames, e.fps_num, e.fps_den);
            uint64_t elapsed = asset_player_us(clock);
            uint32_t work = now - frame_start;
            unsigned frame_late = elapsed > deadline;
            late += frame_late;
            if (stats.sent) {
                asset_player_frame_stats(frames, &completion, stamp_us, work, stats.decode, frame_late);
            }
            while (elapsed < deadline) {
                /* Always block, even for a fractional tick. Recheck the
                 * absolute frame deadline after an early tick boundary. */
                uint32_t ms = (uint32_t)((deadline - elapsed + 999U) / 1000U);
#if CC35_WIFI
                if (ms > 10U) { ms = 10U; }
#if CC35_PLAY_STOP
                if (asset_service_stop_requested()) { break; }
#endif
                if (asset_service_upload_pending()) { break; }
#endif
#if CC35_VIDEO_PROFILE
                uint32_t sleep_start = prof_cycles();
#endif
                TickType_t ticks_to_wait = pdMS_TO_TICKS(ms);
                vTaskDelay(ticks_to_wait ? ticks_to_wait : 1);
#if CC35_VIDEO_PROFILE
                stats.profile[ASSET_PROFILE_SLEEP] += prof_cycles() - sleep_start;
#endif
                now = prof_cycles(); clock += (uint32_t)(now - previous); previous = now;
                elapsed = asset_player_us(clock);
            }
            if (!stats.sent) {
                /* Catch-up playback may already be past the deadline. The synthetic stamp
                 * must not extend past the start of the next frame. */
                uint32_t now_us = sys_stats_now_us();
                if (stamp_us - now_us <= latency_us) { stamp_us = now_us; }
                asset_player_frame_stats(frames, &completion, stamp_us, work, stats.decode, frame_late);
            }
#if CC35_VIDEO_PROFILE
            video_profile_record(stats.profile);
#endif
            taskYIELD();
        }
    }
#if CC35_WIFI
playback_done:
#endif
    sys_stats_play_end();
    (void)st7789_wait();
    lcd_buffers_release(LCD_BUFFERS_BENCH);
#if CC35_XFLASH
    /* Also on errors and aborts: stop the producer, wait out its read, free the ring. */
    if (stream && asset_xflash_play_end(xplay) && !errors) { ++errors; }
#endif
    uint64_t us = asset_player_us(clock);
    uint32_t fps = us ? (uint32_t)((uint64_t)frames * 1000000000U / us) : 0;
    char *text = asset_player_play_text;
    const size_t capacity = sizeof(asset_player_play_text);
    st7789_window_stats_t windows = st7789_window_stats();
    uint32_t ticks = (uint32_t)xTaskGetTickCount() - start_tick;
    uint32_t idle_pct = ticks ? (cc35_idle_ticks() - idle) * 100U / ticks : 0;
    snprintf(text, capacity, "ASSET PLAY %s src=%s frames=%lu target_fps=%lu/%lu achieved_fps=%lu.%03lu late=%lu decode_us_avg=%llu decode_us_max=%llu spi_wait_us/frame=%llu decoded_bytes/frame=%llu sent_bytes/frame=%llu compressed_bytes/frame=%llu elapsed_us=%llu errors=%lu windows_cmd=%lu windows_continued=%lu idle_pct=%lu" PLAY_INTERRUPT_FMT,
        e.name, asset_player_source_name(), (unsigned long)frames, (unsigned long)e.fps_num, (unsigned long)e.fps_den,
        (unsigned long)(fps / 1000), (unsigned long)(fps % 1000), (unsigned long)late,
        (unsigned long long)(frames ? asset_player_us(decode) / frames : 0),
        (unsigned long long)asset_player_us(maximum), (unsigned long long)(frames ? asset_player_us(wait) / frames : 0),
        (unsigned long long)(frames ? decoded / frames : 0), (unsigned long long)(frames ? sent / frames : 0),
        (unsigned long long)(frames ? compressed / frames : 0), (unsigned long long)us, (unsigned long)errors,
        (unsigned long)windows.windows_cmd, (unsigned long)windows.windows_continued, (unsigned long)idle_pct PLAY_INTERRUPT_ARGS);
    size_t used = strlen(text);
#if CC35_XFLASH
    if (stream) {
        asset_xflash_play_format(xplay, us, text + used, capacity - used);
        used = strlen(text);
    }
#endif
    sys_stats_play_format(text + used, capacity - used);
    cc35_console_write(text);
#if CC35_VIDEO_PROFILE
    video_profile_report();
#endif
#if CC35_VIDEO_PREFETCH
    video_prefetch_report();
#endif
    return errors ? -1 : 0;
}

static int asset_player_provide(void *context, uint32_t frame)
{
    (void)context;
    asset_error_t error = asset_anim_decode(&asset_player_decoder, frame, asset_player_pixels, sizeof(asset_player_pixels));
    if (error) { ++asset_player_anim_errors; }
    return error == ASSET_OK;
}

static void asset_player_descriptor(lv_image_dsc_t *d, const asset_entry_t *e, const uint8_t *data)
{
    memset(d, 0, sizeof(*d));
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = e->format == ASSET_RGB565A8 ? LV_COLOR_FORMAT_RGB565A8 : LV_COLOR_FORMAT_RGB565;
    d->header.w = e->width; d->header.h = e->height; d->header.stride = e->width * 2;
    d->data_size = e->frame_bytes; d->data = data;
}

int asset_player_scene(lv_display_t *display)
{
    asset_pack_t *pack = asset_player_pack();
    asset_entry_t e;
    int found = asset_player_id[0] && !asset_pack_find(pack, asset_player_id, &asset_player_animation);
    if (!found) {
        for (uint32_t i = 0; i < pack->count; ++i) {
            asset_pack_entry(pack, i, &e);
            if (e.type == ASSET_ANIM && e.frame_bytes <= ASSET_FRAME_CAPACITY) {
                asset_player_animation = e; found = 1; break;
            }
        }
    }
    if (!found || (asset_player_animation.type != ASSET_ANIM && asset_player_animation.type != ASSET_IMAGE) ||
        asset_player_animation.frame_bytes > ASSET_FRAME_CAPACITY) { return -1; }
    asset_anim_begin(&asset_player_decoder, &asset_player_animation);
    ui_assets_source_t source = {0};
    source.id = asset_player_animation.name;
    source.frames = asset_player_animation.frames;
    source.fps_num = asset_player_animation.fps_num; source.fps_den = asset_player_animation.fps_den;
    source.provide = asset_player_provide;
    asset_player_descriptor(&source.animation, &asset_player_animation, asset_player_pixels);
    for (uint32_t i = 0; i < pack->count; ++i) {
        asset_pack_entry(pack, i, &e);
        if (e.type == ASSET_IMAGE && e.frame_bytes <= sizeof(asset_player_still)) {
            asset_anim_t still;
            asset_anim_begin(&still, &e);
            if (asset_anim_decode(&still, 0, asset_player_still, sizeof(asset_player_still))) { return -1; }
            asset_player_descriptor(&source.image, &e, asset_player_still);
            break;
        }
    }
    return ui_assets_create(display, &source);
}

static void asset_player_ack(uint32_t sequence, unsigned status)
{
    char text[80];
    snprintf(text, sizeof(text), "ASSET ACK %lu %u\r\n", (unsigned long)sequence, status);
    cc35_console_write(text);
}

/* `xflash` selects the destination: the chunks are programmed straight into the external
 * flash store instead of landing in the PSRAM pack. Same wire protocol either way. */
static int asset_player_load(uint32_t size, uint32_t crc, uint32_t baud, int xflash)
{
    asset_upload_t upload;
    if (!prof_hz()) { return -1; }
    if (xflash) {
#if CC35_XFLASH
        /* Invalidates the xflash store (erases its envelope) and takes the flash; the PSRAM
         * pack, its retained header and the internal store are not touched. */
        if (asset_xflash_upload_begin(size, crc, &upload)) { return -1; }
#else
        return -1;
#endif
    } else {
        if (!asset_region_fits((uint32_t)(uintptr_t)asset_player_psram, size) ||
            asset_upload_begin(&upload, asset_player_psram, sizeof(asset_player_psram), size, crc)) { return -1; }
        /* A single region cannot retain an old upload: invalidate before any write,
         * including the retained header, so a reset mid-transfer boots as invalid. */
        asset_player_retain_begin();
    }
    memset(&asset_player_wire, 0, sizeof(asset_player_wire));
    char text[96];
    /* A slower request keeps the console open. At the protocol ceiling the
     * switch can be compiled out entirely. */
    bool switch_baud = CC35_CONSOLE_BAUD < ASSET_LOAD_MAX_BAUD && baud > CC35_CONSOLE_BAUD;
    if (!switch_baud) { baud = CC35_CONSOLE_BAUD; }
    snprintf(text, sizeof(text), "ASSET BAUD %lu\r\n", (unsigned long)baud);
    cc35_console_write(text);
    if (switch_baud && cc35_console_reopen(baud)) {
        (void)cc35_console_reopen(CC35_CONSOLE_BAUD);
#if CC35_XFLASH
        if (xflash) { asset_xflash_upload_abort(); }
#endif
        return -1;
    }
    cc35_delay_ms(150);
    cc35_console_write("ASSET READY\r\n");
    uint32_t last = asset_player_ms(), previous = prof_cycles(), naks = 0;
    uint64_t cycles = 0;
    /* `failed` (a flash program/erase error) ends the transfer at once: the host is NAKed and
     * would retry a chunk the flash may already hold part of. */
    while (upload.received < upload.size && !upload.failed && asset_player_ms() - last < 5000) {
        size_t count = cc35_console_read_bytes(asset_player_input, sizeof(asset_player_input));
        if (!count) { cc35_delay_ms(1); }
        else { last = asset_player_ms(); }
        for (size_t i = 0; i < count; ++i) {
            uint32_t sequence; unsigned status;
            if (asset_wire_feed(&asset_player_wire, &upload, asset_player_input[i], &sequence, &status)) {
                if (status) { ++naks; }
                asset_player_ack(sequence, status);
            }
        }
        uint32_t now = prof_cycles(); cycles += (uint32_t)(now - previous); previous = now;
    }
    /* Include full transport CRC + pack validation in the reported rate. */
    asset_error_t error;
#if CC35_XFLASH
    asset_xflash_done_t xdone;
    memset(&xdone, 0, sizeof(xdone));
    if (xflash) {
        /* Read back the whole pack, validate it through a window, and only then commit
         * the envelope (magic last). A failure leaves the store without an envelope. */
        asset_xflash_upload_finish(&upload, &xdone);
        error = (asset_error_t)xdone.status;
    } else
#endif
    {
        error = asset_upload_finish(&upload, &asset_player_ram);
        if (!error) { asset_player_retain_commit(&asset_player_ram); }
    }
    uint32_t now = prof_cycles(); cycles += (uint32_t)(now - previous);
    uint64_t us = asset_player_us(cycles);
    unsigned long kbs = (unsigned long)(us ? (uint64_t)upload.received * 1000 / us : 0);
#if CC35_XFLASH
    if (xflash) {
        snprintf(asset_player_done, sizeof(asset_player_done),
            "ASSET DONE %u bytes=%lu crc=%08lx elapsed_us=%llu KB/s=%lu naks=%lu dest=xflash xflash_valid=%u program_ms=%lu erase_ms=%lu verify_ms=%lu entries=%lu seq=%lu xf_hz=%lu%s%s\r\n",
            (unsigned)error, (unsigned long)upload.received, (unsigned long)crc, (unsigned long long)us, kbs,
            (unsigned long)naks, !error, (unsigned long)xdone.result.program_ms, (unsigned long)xdone.result.erase_ms,
            (unsigned long)xdone.result.verify_ms, (unsigned long)xdone.result.entries,
            (unsigned long)xdone.result.info.sequence, (unsigned long)xdone.xf_hz,
            xdone.reason ? " reason=" : "", xdone.reason ? xdone.reason : "");
    } else
#endif
    {
        snprintf(asset_player_done, sizeof(asset_player_done),
            "ASSET DONE %u bytes=%lu crc=%08lx elapsed_us=%llu KB/s=%lu naks=%lu psram_valid=%u\r\n",
            (unsigned)error, (unsigned long)upload.received, (unsigned long)crc,
            (unsigned long long)us, kbs, (unsigned long)naks, !error);
    }
    cc35_console_write(asset_player_done);
    /* Wait for host confirmation; replay DONE for a retransmitted final chunk. */
    last = asset_player_ms();
    uint8_t byte;
    while (asset_player_ms() - last < 5000) {
        if (!cc35_console_read(&byte)) { cc35_delay_ms(1); continue; }
        if (!asset_player_wire.used && byte == 'X') { break; }
        uint32_t sequence; unsigned status;
        if (asset_wire_feed(&asset_player_wire, &upload, byte, &sequence, &status)) {
            asset_player_ack(sequence, status); cc35_console_write(asset_player_done);
        }
    }
    if (switch_baud) { (void)cc35_console_reopen(CC35_CONSOLE_BAUD); }
    return error ? -1 : 0;
}

static int asset_player_number(const char *s, int base, uint32_t maximum, uint32_t *out)
{
    char *end;
    if (!s || !isxdigit((unsigned char)*s)) { return -1; }
    errno = 0;
    unsigned long n = strtoul(s, &end, base);
    if (errno || *end || n > maximum) { return -1; }
    *out = (uint32_t)n; return 0;
}

void asset_player_restore(void)
{
    asset_pack_t pack;
    asset_retain_info_t info;
    asset_error_t error;
    char text[160];
    /* Full validation of every retained byte: PSRAM can decay while powered, and
     * the header only proves that an upload once finished. */
    uint32_t start = prof_cycles();
    asset_retain_status_t status = asset_retain_restore(asset_player_retain, asset_player_psram,
        sizeof(asset_player_psram), &pack, &info, &error);
    unsigned long ms = prof_hz() ? (unsigned long)(asset_player_us(prof_cycles() - start) / 1000U) : 0UL;
    if (status == ASSET_RETAIN_OK) {
        asset_player_ram = pack;
        asset_player_in_ram = 1;
        asset_player_restored = 1;
        asset_player_sequence = info.sequence;
        snprintf(text, sizeof(text), "ASSET RESTORED bytes=%lu crc=%08lx seq=%lu ms=%lu\r\n",
            (unsigned long)info.size, (unsigned long)info.crc, (unsigned long)info.sequence, ms);
    } else {
        snprintf(text, sizeof(text), "ASSET RESTORE %s reason=%s%s%s ms=%lu\r\n",
            status == ASSET_RETAIN_NONE ? "none" : "invalid", asset_retain_status_string(status),
            status == ASSET_RETAIN_PACK_INVALID ? " detail=" : "",
            status == ASSET_RETAIN_PACK_INVALID ? asset_error_string(error) : "", ms);
        /* A header whose pack no longer validates is dead weight: drop it so the next
         * boot does not repeat the long validation. Header-only failures are cheap. */
        if (status == ASSET_RETAIN_PACK_CRC || status == ASSET_RETAIN_PACK_INVALID) {
            asset_retain_clear(asset_player_retain);
            cc35_cache_flush();
        }
    }
    cc35_console_write(text);
    asset_store_info_t retained = {info.size, info.crc, info.sequence};
    (void)asset_flash_store_boot(asset_player_psram, sizeof(asset_player_psram),
        status == ASSET_RETAIN_OK ? &retained : NULL, &asset_player_stored);
    (void)asset_player_pack();
    snprintf(text, sizeof(text), "ASSET BOOT src=%s bytes=%lu\r\n", asset_player_source(), (unsigned long)asset_player_pack()->size);
    cc35_console_write(text);
}

int asset_player_command(const char *line)
{
    char command[128], *args[7]; unsigned count = 0;
    while (isspace((unsigned char)*line)) { ++line; }
    if (strlen(line) >= sizeof(command)) { return 0; }
    strcpy(command, line);
    for (char *t = strtok(command, " \t"); t && count < 7; t = strtok(NULL, " \t")) { args[count++] = t; }
    if (!count) { return 0; }
    for (char *p = args[0]; *p; ++p) { *p = (char)toupper((unsigned char)*p); }
    if (strcmp(args[0], "ASSET")) { return 0; }
    if (asset_player_reset_queued) { cc35_console_write("ASSET ERROR reset pending\r\n"); return 1; }
    if (count < 2) { asset_player_help(); return 1; }
    for (char *p = args[1]; *p; ++p) { *p = (char)toupper((unsigned char)*p); }
    int was_paused = lvport_asset_pause();
    if (was_paused < 0) {
        cc35_console_write("ASSET ERROR LVGL unavailable\r\n"); return 1;
    }
    int status = -1;
    uint32_t a = 0, b = 0, baud = 1000000;
    if (count == 2 && !strcmp(args[1], "LIST")) { status = asset_player_list(); }
    else if (count == 2 && !strcmp(args[1], "XINFO")) {
#if CC35_XFLASH
        asset_xflash_xinfo(); status = 0;
#else
        cc35_console_write("ASSET XINFO present=0 reason=CC35_XFLASH=0\r\n");
#endif
    }
    else if (count == 2 && !strcmp(args[1], "VERIFY")) {
#if CC35_XFLASH
        status = asset_xflash_verify_command();
#else
        cc35_console_write("ASSET VERIFY refused reason=CC35_XFLASH=0\r\n");
#endif
    }
#if CC35_FLASH_RADIO_TEST
    else if (count == 2 && !strcmp(args[1], "STORE")) {
        cc35_console_write(flash_stress_invalidated() ? "ASSET STORE absent reason=stress_invalidated\r\n" :
            "ASSET STORE state=unchanged (boot log reports validation)\r\n");
        status = 0;
    }
#endif
    else if (count == 2 && (!strcmp(args[1], "SAVE") || !strcmp(args[1], "ERASE"))) {
        const char *reason = asset_player_save_request(!strcmp(args[1], "SAVE") ? ASSET_STORE_SAVE : ASSET_STORE_ERASE);
        if (reason) { cc35_console_write("ASSET SAVE/ERASE refused reason="); cc35_console_write(reason); cc35_console_write("\r\n"); }
        status = reason ? -1 : 0;
    }
    else if (count == 2 && !strcmp(args[1], "COPY")) { status = asset_player_copy(); }
    else if (count == 2 && !strcmp(args[1], "FORGET")) {
        asset_player_forget();
        cc35_console_write("ASSET FORGET retained header cleared; src=builtin (RESET reloads store)\r\n");
        status = 0;
    }
    else if (count == 3 && !strcmp(args[1], "SRC")) {
        for (char *p = args[2]; *p; ++p) { *p = (char)toupper((unsigned char)*p); }
        if (!strcmp(args[2], "FLASH") || !strcmp(args[2], "BUILTIN")) {
            memset(&asset_player_stored, 0, sizeof(asset_player_stored));
            asset_player_in_ram = 0; status = 0;
#if CC35_XFLASH
            asset_xflash_deselect();
#endif
        }
        else if (!strcmp(args[2], "PSRAM") && asset_player_ram.count) {
            asset_player_in_ram = 1; status = 0;
#if CC35_XFLASH
            asset_xflash_deselect();
#endif
        }
        else if (!strcmp(args[2], "XFLASH")) {
#if CC35_XFLASH
            /* Opening trusts a valid envelope plus the pack header and manifest checks. */
            status = asset_xflash_select();
#else
            cc35_console_write("ASSET SRC xflash refused reason=CC35_XFLASH=0\r\n");
#endif
        }
    } else if (count >= 3 && !strcmp(args[1], "PLAY")) {
        bool noaudio;
        if (asset_playback_options(count - 3, args + 3, &a, &noaudio)) {
#if CC35_WIFI && CC35_PLAY_STOP
            asset_service_play_begin();
#endif
            status = asset_player_play(args[2], a, noaudio);
#if CC35_WIFI && CC35_PLAY_STOP
            asset_service_play_end();
#endif
        }
    } else if (count == 3 && !strcmp(args[1], "ANIM")) {
        asset_entry_t e;
        if (!asset_pack_find(asset_player_pack(), args[2], &e) && (e.type == ASSET_ANIM || e.type == ASSET_IMAGE) && e.frame_bytes <= ASSET_FRAME_CAPACITY) {
            strcpy(asset_player_id, e.name); status = 0;
        }
    } else if (count >= 4 && !strcmp(args[1], "LOAD")) {
        /* ASSET LOAD <bytes> <crc32hex> [baud] [xflash] */
        unsigned arguments = count;
        int xflash = 0;
        for (char *p = args[count - 1]; *p; ++p) { *p = (char)toupper((unsigned char)*p); }
        if (!strcmp(args[count - 1], "XFLASH")) { xflash = 1; --arguments; }
        if ((arguments == 4 || arguments == 5) &&
            !asset_player_number(args[2], 10, xflash ? UINT32_MAX : ASSET_PSRAM_CAPACITY, &a) &&
            !asset_player_number(args[3], 16, UINT32_MAX, &b) &&
            (arguments == 4 || !asset_player_number(args[4], 10, ASSET_LOAD_MAX_BAUD, &baud)) && baud >= 115200) {
#if !CC35_XFLASH
            if (xflash) { cc35_console_write("ASSET LOAD xflash refused reason=CC35_XFLASH=0\r\n"); }
            else
#endif
            status = asset_player_load(a, b, baud, xflash);
        }
    }
    lvport_asset_return(was_paused);
    cc35_console_write(status ? "ASSET ERROR invalid command/id/source/size, decode or transfer; PSRAM may be invalid; ASSET SRC flash\r\n" : "ASSET OK\r\n");
    return 1;
}

void asset_player_help(void)
{
    cc35_console_write("ASSET LIST | COPY | FORGET | SAVE | ERASE | SRC flash|psram|xflash | PLAY <id> [loops=1] [noaudio] | ANIM <id>\r\n"
        "ASSET LOAD <bytes> <crc32hex> [baud=1000000] [xflash] (tools/packload.py) | XINFO | VERIFY\r\n");
#if CC35_VIDEO_PROFILE
    cc35_console_write("MEM BENCH\r\n");
#endif
#if CC35_VIDEO_PROFILE || CC35_VIDEO_XFER
    cc35_console_write("LCD VIDEO TEST\r\n");
#endif
#if CC35_VIDEO_XFER == 2
    cc35_console_write("LCD HDR32 <bytes=4..128, multiple of 4>\r\n");
#endif
}

#if CC35_WIFI
void *asset_player_receive_begin(void)
{
    if (asset_player_reset_queued) { return NULL; }
    (void)asset_player_pack();
    /* Falls back to flash and invalidates the retained header before the first byte. */
    asset_player_retain_begin();
    return asset_player_psram;
}
asset_error_t asset_player_receive_finish(asset_http_cursor_t *cursor, uint32_t *entries)
{
    if (cursor->data != asset_player_psram || cursor->size > sizeof(asset_player_psram)) {
        return ASSET_ERR_BOUNDS;
    }
    asset_error_t error = asset_http_finish(cursor, &asset_player_ram);
    *entries = asset_player_ram.count;
    if (!error) { asset_player_retain_commit(&asset_player_ram); asset_player_in_ram = 1; }
    return error;
}
size_t asset_player_snapshot(char *out, size_t capacity)
{
    asset_pack_t *pack = asset_player_pack();
    int n = snprintf(out, capacity, "{\"source\":\"%s\",\"psram_valid\":%s,\"restored\":%s,\"seq\":%lu,\"bytes\":%lu,\"capacity\":%u,\"store_capacity\":%u,\"entries\":[",
        asset_player_source(), asset_player_ram.count ? "true" : "false",
        asset_player_restored ? "true" : "false", (unsigned long)asset_player_sequence,
        (unsigned long)pack->size, ASSET_PSRAM_CAPACITY, ASSET_STORE_CAPACITY);
    if (n < 0 || (size_t)n >= capacity) { return 0; }
    size_t used = (size_t)n;
    for (uint32_t i = 0; i < pack->count; ++i) {
        asset_entry_t e; asset_pack_entry(pack, i, &e);
        n = snprintf(out + used, capacity - used, "%s{\"id\":\"%s\",\"type\":%u,\"frames\":%lu,\"fps_num\":%lu,\"fps_den\":%lu,\"playable\":%s}",
            i ? "," : "", e.name, (unsigned)e.type, (unsigned long)e.frames,
            (unsigned long)e.fps_num, (unsigned long)e.fps_den,
            e.type == ASSET_VIDEO || (e.type == ASSET_ANIM && e.frame_bytes <= ASSET_FRAME_CAPACITY) ? "true" : "false");
        if (n < 0 || (size_t)n >= capacity - used) { return 0; } used += (size_t)n;
    }
    if (capacity - used < 3) { return 0; } memcpy(out + used, "]}", 3); return used + 2;
}
#endif
#endif /* ASSET_PLAYER_AMBIENT_TEST */
