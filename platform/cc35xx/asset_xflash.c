#include "asset_xflash.h"
#if CC35_XFLASH
#include "asset_audio.h"
#include "bringup.h"
#include "lcd_buffers.h"
#include "xflash.h"
#include <FreeRTOS.h>
#include <semphr.h>
#include <task.h>
#include <stdio.h>
#include <string.h>

/* All state is DMEM (".internalRAM.bss.xstream"): X2 adds nothing to DTCM, which the LCD
 * and LVGL need. The frame ring is PSRAM, carved from the top of the pack region. */
#define AXF_SECTION __attribute__((section(".internalRAM.bss.xstream")))
#define AXF_STACK_BYTES 3072U
/* One LCD DMEM band: a direct-DMA read window of exactly one SPI job (<= 16383 B). */
#define AXF_WINDOW_BYTES ASSET_BAND_BYTES
/* X1 measured 2.3 MB/s into PSRAM at 40 MHz; 20 MHz (the probe default) is too slow for
 * a detailed 20 fps clip. The commands raise SPI0 for their duration and restore it. */
#define AXF_STREAM_HZ 40000000U
/* Same priority as the X1 bench task, which streamed 2.3 MB/s beside a 30 fps video
 * with no late frame. It only runs when the consumer sleeps or blocks on SPI DMA. */
#define AXF_PRIORITY CC35_PRIO_MEDIA
#define AXF_WAIT_MS 10000U

static uint8_t axf_ring[ASSET_STREAM_RING_BYTES] __attribute__((section(".asset_ring"), aligned(32)));
static asset_stream_t axf_stream AXF_SECTION;
static asset_xstore_writer_t axf_writer AXF_SECTION;
static StackType_t axf_stack[AXF_STACK_BYTES / sizeof(StackType_t)] __attribute__((section(".internalRAM.bss.xstream"), aligned(8)));
static StaticTask_t axf_tcb AXF_SECTION;
static StaticSemaphore_t axf_ready_storage AXF_SECTION, axf_space_storage AXF_SECTION, axf_done_storage AXF_SECTION;
static SemaphoreHandle_t axf_ready AXF_SECTION, axf_space AXF_SECTION, axf_done AXF_SECTION;
static TaskHandle_t axf_task_handle AXF_SECTION;
static struct {
    int selected, held, claimed;
    asset_xstore_open_t open;
    uint32_t capacity, saved_hz, hz;
    uint8_t *window;
    const char *reason;               /* why the sink failed */
    volatile uint32_t stop, running;  /* consumer -> producer, producer -> consumer */
    volatile uint32_t read_us;
} axf AXF_SECTION;

static asset_xflash_play_t axf_play AXF_SECTION;
static asset_xentry_t axf_scratch AXF_SECTION;   /* one manifest record for lookups, off the console stack */

static uint32_t axf_now(void *context) { (void)context; return xflash_us(); }
static int axf_read(void *context, uint32_t address, void *dst, size_t bytes)
{
    (void)context;
    /* xflash_read refuses memory the SPI DMA cannot write (-6) before it touches the bus:
     * PSRAM and the console stack then take the 4 KiB DMEM bounce path. */
    int result = xflash_read(address, dst, bytes);
    return result == -6 ? xflash_read_any(address, dst, bytes) : result;
}
static int axf_erase(void *context, uint32_t address, uint32_t bytes)
{
    (void)context;
    int result = xflash_erase(address, bytes);
    /* A part without a 64 KiB erase opcode (SFDP says so): sixteen 4 KiB sectors. The
     * driver refuses before any bus traffic, so nothing was erased yet. */
    if (result == -5 && bytes == ASSET_XSTORE_BLOCK) {
        for (uint32_t offset = 0; !result && offset < bytes; offset += 4096U) { result = xflash_erase(address + offset, 4096U); }
    }
    return result;
}
static int axf_program(void *context, uint32_t address, const void *src, size_t bytes)
{
    (void)context;
    return xflash_program(address, src, bytes);
}
static const asset_xstore_io_t axf_io = {NULL, axf_read, axf_erase, axf_program, axf_now};

static void axf_say(const char *text) { cc35_console_write(text); }

static int axf_device(xflash_info_t *info, const char *what)
{
    int result = xflash_info(info);
    if (result) {
        char text[96];
        snprintf(text, sizeof(text), "%s refused reason=%s\r\n", what, result == -1 ? "absent" : xflash_error(result));
        axf_say(text);
    }
    return result;
}

static void axf_refuse(const char *what, asset_xstore_status_t status, asset_error_t detail)
{
    char text[128];
    snprintf(text, sizeof(text), "%s refused reason=%s%s%s\r\n", what, asset_xstore_status_string(status),
        detail ? " detail=" : "", detail ? asset_error_string(detail) : "");
    axf_say(text);
}

int asset_xflash_selected(void) { return axf.selected; }
void asset_xflash_deselect(void) { axf.selected = 0; }

uint32_t asset_xflash_capacity(void)
{
    xflash_info_t info;
    return xflash_info(&info) ? 0U : asset_xstore_capacity(info.id.bytes);
}

/* Envelope + pack header + manifest. The manifest lands in the ring (idle outside a stream). */
static asset_xstore_status_t axf_open(uint32_t capacity, asset_error_t *detail)
{
    return asset_xstore_open(&axf_io, capacity, axf_ring, ASSET_MANIFEST_MAX, &axf.open, detail);
}

int asset_xflash_select(void)
{
    xflash_info_t info;
    asset_error_t detail = ASSET_OK;
    axf.selected = 0;
    if (axf_device(&info, "ASSET SRC xflash")) { return -1; }
    asset_xstore_status_t status = axf_open(asset_xstore_capacity(info.id.bytes), &detail);
    if (status != ASSET_XSTORE_OK) { axf_refuse("ASSET SRC xflash", status, detail); return -1; }
    axf.selected = 1;
    return 0;
}

int asset_xflash_summary(asset_xflash_summary_t *summary)
{
    xflash_info_t info;
    asset_error_t detail = ASSET_OK;
    if (!axf.selected) { axf_say("ASSET xflash not selected reason=no_store\r\n"); return -1; }
    if (axf_device(&info, "ASSET xflash")) { axf.selected = 0; return -1; }
    uint32_t capacity = asset_xstore_capacity(info.id.bytes);
    asset_xstore_status_t status = axf_open(capacity, &detail);
    if (status != ASSET_XSTORE_OK) { axf_refuse("ASSET xflash", status, detail); axf.selected = 0; return -1; }
    summary->size = axf.open.info.size;
    summary->count = axf.open.pack.count;
    summary->crc = axf.open.info.crc;
    summary->sequence = axf.open.info.sequence;
    summary->capacity = capacity;
    return 0;
}

int asset_xflash_entry_stats(uint32_t index, asset_entry_t *entry, uint32_t codecs[4], uint32_t *payload)
{
    asset_reader_t reader = asset_xstore_reader(&axf_io);
    asset_xentry_t x;
    if (asset_xpack_entry(&reader, &axf.open.pack, index, &x)) { return -1; }
    *entry = x.entry;
    memset(codecs, 0, 4 * sizeof(uint32_t));
    *payload = 0;
    /* The descriptor table is read in 4092-byte windows (341 descriptors) through the idle ring. */
    uint8_t *window = axf_ring + ASSET_STREAM_SLOT_BYTES;
    uint32_t blocks = x.entry.frames * x.entry.blocks_per_frame, per_read = 4092U / ASSET_BLOCK_SIZE;
    for (uint32_t b = 0; b < blocks;) {
        uint32_t take = blocks - b < per_read ? blocks - b : per_read;
        if (axf_read(NULL, ASSET_XSTORE_DATA + x.offset + b * ASSET_BLOCK_SIZE, window, (size_t)take * ASSET_BLOCK_SIZE)) { return -1; }
        for (uint32_t k = 0; k < take; ++k) {
            uint32_t codec = asset_read_u32(window + k * ASSET_BLOCK_SIZE);
            ++codecs[codec < 4U ? codec : 3U];
            *payload += asset_read_u32(window + k * ASSET_BLOCK_SIZE + 4);
        }
        b += take;
    }
    return 0;
}

void asset_xflash_xinfo(void)
{
    char text[288];
    xflash_info_t info;
    asset_error_t detail = ASSET_OK;
    if (xflash_info(&info)) { axf_say("ASSET XINFO present=0 reason=absent\r\n"); return; }
    uint32_t capacity = asset_xstore_capacity(info.id.bytes);
    asset_xstore_status_t status = axf_open(capacity, &detail);
    int used = snprintf(text, sizeof(text), "ASSET XINFO present=1 jedec=%06lx name=%s device_bytes=%lu limited=%u capacity=%lu hz=%lu store=%s",
        (unsigned long)info.id.jedec, info.id.name, (unsigned long)info.id.bytes, info.id.limited,
        (unsigned long)capacity, (unsigned long)info.hz, status == ASSET_XSTORE_OK ? "valid" : asset_xstore_status_string(status));
    if (status == ASSET_XSTORE_OK) {
        snprintf(text + used, sizeof(text) - (size_t)used, " bytes=%lu pack_crc=%08lx seq=%lu entries=%lu selected=%u\r\n",
            (unsigned long)axf.open.info.size, (unsigned long)axf.open.info.crc, (unsigned long)axf.open.info.sequence,
            (unsigned long)axf.open.pack.count, axf.selected != 0);
    } else {
        snprintf(text + used, sizeof(text) - (size_t)used, "%s%s\r\n", detail ? " detail=" : "", detail ? asset_error_string(detail) : "");
    }
    axf_say(text);
}

/* Take the flash for an operation that streams a lot of it: exclusive against the XF
 * console, optionally the LCD DMEM band as a direct-DMA read window, SPI0 at 40 MHz. */
static int axf_hold(int window, const char *what)
{
    xflash_info_t info;
    char text[96];
    if (axf_device(&info, what)) { return -1; }
    if (xflash_exclusive_begin()) {
        snprintf(text, sizeof(text), "%s refused reason=busy (XF BENCH running or flash in use)\r\n", what);
        axf_say(text);
        return -1;
    }
    if (window) {
        if (lcd_buffers_claim(LCD_BUFFERS_BENCH)) {
            xflash_exclusive_end();
            snprintf(text, sizeof(text), "%s refused reason=lcd_buffers_busy\r\n", what);
            axf_say(text);
            return -1;
        }
        axf.window = (uint8_t *)lcd_buffers_get(LCD_BUFFERS_BENCH, 1, 0);
        axf.claimed = 1;
    }
    axf.held = 1;
    axf.capacity = asset_xstore_capacity(info.id.bytes);
    axf.hz = info.hz;
    axf.saved_hz = 0;
    if (info.hz && info.hz < AXF_STREAM_HZ && !xflash_set_hz(AXF_STREAM_HZ)) {
        axf.saved_hz = info.hz;
        axf.hz = AXF_STREAM_HZ;
        if (!xflash_info(&info)) { axf.hz = info.hz; }
    }
    return 0;
}

static void axf_release(void)
{
    if (axf.saved_hz) { (void)xflash_set_hz(axf.saved_hz); axf.saved_hz = 0; }
    if (axf.claimed) { lcd_buffers_release(LCD_BUFFERS_BENCH); axf.claimed = 0; axf.window = NULL; }
    if (axf.held) { xflash_exclusive_end(); axf.held = 0; }
}

int asset_xflash_verify_command(void)
{
    char text[200];
    asset_xstore_result_t result;
    if (axf_hold(1, "ASSET VERIFY")) { return -1; }
    const char *reason = asset_xstore_verify(&axf_io, axf.capacity, axf.window, AXF_WINDOW_BYTES, axf_ring, ASSET_MANIFEST_MAX, &result);
    if (reason) {
        snprintf(text, sizeof(text), "ASSET VERIFY crc=fail reason=%s%s%s\r\n", reason,
            result.detail ? " detail=" : "", result.detail ? asset_error_string(result.detail) : "");
    } else {
        snprintf(text, sizeof(text), "ASSET VERIFY crc=ok bytes=%lu pack_crc=%08lx seq=%lu entries=%lu verify_ms=%lu KB/s=%lu xf_hz=%lu\r\n",
            (unsigned long)result.info.size, (unsigned long)result.info.crc, (unsigned long)result.info.sequence,
            (unsigned long)result.entries, (unsigned long)result.verify_ms,
            (unsigned long)(result.verify_ms ? (uint64_t)result.info.size / result.verify_ms : 0), (unsigned long)axf.hz);
    }
    axf_say(text);
    axf_release();
    return reason ? -1 : 0;
}

/* ---- upload ---- */

static int axf_sink(void *context, uint32_t offset, const void *data, uint32_t size)
{
    (void)context;
    if (offset != axf_writer.written) { axf.reason = "sequence"; return -1; }
    axf.reason = asset_xstore_write(&axf_writer, data, size);
    return axf.reason != NULL;
}

int asset_xflash_upload_begin(uint32_t size, uint32_t crc, asset_upload_t *upload)
{
    char text[128];
    axf.selected = 0;                      /* the store is about to stop being valid */
    axf.reason = NULL;
    if (axf_hold(1, "ASSET LOAD xflash")) { return -1; }
    const char *reason = NULL;
    if (size < ASSET_HEADER_SIZE || size > axf.capacity) {
        snprintf(text, sizeof(text), "ASSET LOAD xflash refused reason=size capacity=%lu\r\n", (unsigned long)axf.capacity);
        axf_say(text);
        axf_release();
        return -1;
    }
    reason = asset_xstore_begin(&axf_writer, &axf_io, axf.capacity, size, crc);
    if (!reason && asset_upload_begin_sink(upload, axf.capacity, size, crc, axf_sink, NULL)) { reason = "sink"; }
    if (reason) {
        snprintf(text, sizeof(text), "ASSET LOAD xflash refused reason=%s\r\n", reason);
        axf_say(text);
        axf_release();
        return -1;
    }
    return 0;
}

void asset_xflash_upload_finish(const asset_upload_t *upload, asset_xflash_done_t *done)
{
    memset(done, 0, sizeof(*done));
    const char *reason;
    if (upload->failed) { reason = axf.reason ? axf.reason : "program"; }
    else if (upload->received != upload->size) { reason = "incomplete"; }
    else { reason = asset_xstore_finish(&axf_writer, axf.window, AXF_WINDOW_BYTES, axf_ring, ASSET_MANIFEST_MAX, &done->result); }
    done->reason = reason;
    /* ASSET DONE's first field is an asset_error_t: pack faults keep their own code. */
    done->status = !reason ? 0U : !strcmp(reason, "pack_invalid") ? (unsigned)done->result.detail :
        !strcmp(reason, "readback_crc") ? (unsigned)ASSET_ERR_CRC : !strcmp(reason, "incomplete") ? (unsigned)ASSET_ERR_BOUNDS :
        (unsigned)ASSET_ERR_IO;
    done->result.erase_ms = (uint32_t)(axf_writer.erase_us / 1000U);
    done->result.program_ms = (uint32_t)(axf_writer.program_us / 1000U);
    if (reason) { done->result.verify_ms = (uint32_t)(axf_writer.verify_us / 1000U); }
    done->xf_hz = axf.hz;
    axf_release();
}

void asset_xflash_upload_abort(void) { axf_release(); }

/* ---- streaming playback ---- */

static void axf_drain(SemaphoreHandle_t semaphore) { while (xSemaphoreTake(semaphore, 0) == pdTRUE) { } }

static void axf_producer(void *argument)
{
    (void)argument;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (!axf.stop && asset_stream_more(&axf_stream)) {
            if (xSemaphoreTake(axf_space, portMAX_DELAY) != pdTRUE || axf.stop) { break; }
            uint32_t begin = xflash_us();
            asset_error_t error = asset_stream_produce(&axf_stream);
            axf.read_us += xflash_us() - begin;
            /* A token on failure too: it wakes a consumer that waits for a frame that never comes. */
            (void)xSemaphoreGive(axf_ready);
            if (error != ASSET_OK) { break; }
        }
        axf.running = 0;
        (void)xSemaphoreGive(axf_done);
    }
}

asset_xflash_play_t *asset_xflash_play_state(void) { return &axf_play; }

int asset_xflash_play_find(const char *id, asset_entry_t *entry, asset_xflash_play_t *play, bool noaudio)
{
    char text[128];
    asset_xflash_summary_t summary;
    memset(play, 0, sizeof(*play));
    if (asset_xflash_summary(&summary)) { return -1; }
    asset_reader_t reader = asset_xstore_reader(&axf_io);
    if (asset_xpack_find(&reader, &axf.open.pack, id, &play->entry) != ASSET_OK) {
        snprintf(text, sizeof(text), "ASSET PLAY %.31s src=xflash error=not_found\r\n", id);
        axf_say(text);
        return -1;
    }
    if (play->entry.entry.type != ASSET_VIDEO) {
        snprintf(text, sizeof(text), "ASSET PLAY %.31s src=xflash error=not_video\r\n", id);
        axf_say(text);
        return -1;
    }
    /* X2 streams video bands only. An explicit noaudio request can use the same stream. */
    char partner[32];
    asset_xentry_t *audio = &axf_scratch;
    if (!noaudio && strlen(id) + sizeof(ASSET_AUDIO_SUFFIX) <= sizeof(partner)) {
        snprintf(partner, sizeof(partner), "%s%s", id, ASSET_AUDIO_SUFFIX);
        if (asset_xpack_find(&reader, &axf.open.pack, partner, audio) == ASSET_OK && audio->entry.type == ASSET_AUDIO) {
            snprintf(text, sizeof(text), "ASSET PLAY %.31s src=xflash error=unsupported reason=audio_on_xflash\r\n", id);
            axf_say(text);
            return -1;
        }
    }
    *entry = play->entry.entry;
    return 0;
}

int asset_xflash_play_begin(asset_xflash_play_t *play, uint32_t loops)
{
    char text[128];
    if (axf_hold(0, "ASSET PLAY")) { return -1; }
    if (!axf_ready) {
        axf_ready = xSemaphoreCreateCountingStatic(16, 0, &axf_ready_storage);
        axf_space = xSemaphoreCreateCountingStatic(16, 0, &axf_space_storage);
        axf_done = xSemaphoreCreateCountingStatic(4, 0, &axf_done_storage);
    }
    if (!axf_task_handle) {
        axf_task_handle = xTaskCreateStatic(axf_producer, "xstream", sizeof(axf_stack) / sizeof(StackType_t), NULL,
            AXF_PRIORITY, axf_stack, &axf_tcb);
    }
    asset_reader_t reader = asset_xstore_reader(&axf_io);
    if (!axf_task_handle || asset_stream_begin(&axf_stream, &reader, &play->entry, loops, axf_ring) != ASSET_OK) {
        axf_say("ASSET PLAY src=xflash error=stream_setup\r\n");
        axf_release();
        return -1;
    }
    axf_drain(axf_ready); axf_drain(axf_space); axf_drain(axf_done);
    play->loops = loops;
    play->xf_hz = axf.hz;
    axf.stop = 0; axf.running = 1; axf.read_us = 0;
    for (unsigned i = 0; i < ASSET_STREAM_SLOTS; ++i) { (void)xSemaphoreGive(axf_space); }
    xTaskNotifyGive(axf_task_handle);
    /* Prefill: the whole ring before the first frame, or every frame of a short clip. */
    uint32_t need = axf_stream.total < ASSET_STREAM_SLOTS ? axf_stream.total : ASSET_STREAM_SLOTS, begin = xflash_us();
    while (asset_stream_ready(&axf_stream) < need && axf_stream.error == ASSET_OK && axf.running &&
           xflash_us() - begin < AXF_WAIT_MS * 1000U) { vTaskDelay(1); }
    play->prefill_us = xflash_us() - begin;
    play->prefill_bytes = axf_stream.bytes_read;
    if (asset_stream_ready(&axf_stream) < need) {
        asset_error_t error = axf_stream.error;
        asset_xflash_play_end(play);
        snprintf(text, sizeof(text), "ASSET PLAY src=xflash error=prefill reason=%s\r\n", error ? asset_error_string(error) : "timeout");
        axf_say(text);
        return -1;
    }
    return 0;
}

int asset_xflash_play_next(asset_xflash_play_t *play, asset_entry_t *view)
{
    if (xSemaphoreTake(axf_ready, 0) != pdTRUE) {
        /* The producer is behind: wait, never skip (later frames depend on this one). */
        uint32_t begin = xflash_us();
        ++play->underruns;
        if (xSemaphoreTake(axf_ready, pdMS_TO_TICKS(AXF_WAIT_MS)) != pdTRUE) { return -1; }
        uint32_t stall = xflash_us() - begin;
        if (stall > play->stall_us_max) { play->stall_us_max = stall; }
    }
    return asset_stream_peek(&axf_stream, view) != ASSET_OK;
}

void asset_xflash_play_release(void)
{
    asset_stream_release(&axf_stream);
    (void)xSemaphoreGive(axf_space);
}

int asset_xflash_play_end(asset_xflash_play_t *play)
{
    axf.stop = 1;
    (void)xSemaphoreGive(axf_space);
    /* The producer may be inside a read (about 50 ms for a full frame); wait it out
     * before the ring or the flash change hands. */
    (void)xSemaphoreTake(axf_done, pdMS_TO_TICKS(AXF_WAIT_MS));
    play->read_us = axf.read_us;
    play->bytes_read = axf_stream.bytes_read;
    int failed = axf_stream.error != ASSET_OK;
    axf_release();
    return failed;
}

void asset_xflash_play_format(const asset_xflash_play_t *play, uint64_t elapsed_us, char *out, size_t capacity)
{
    uint64_t rate = play->read_us ? (uint64_t)play->bytes_read * 1000U / play->read_us : 0;
    uint64_t need = elapsed_us ? (uint64_t)(play->bytes_read - play->prefill_bytes) * 1000U / elapsed_us : 0;
    snprintf(out, capacity, " underruns=%lu stall_us_max=%lu prefill_ms=%lu flash_kbs=%lu flash_need_kbs=%lu ring_slots=%u xf_hz=%lu",
        (unsigned long)play->underruns, (unsigned long)play->stall_us_max, (unsigned long)((play->prefill_us + 500U) / 1000U),
        (unsigned long)rate, (unsigned long)need, ASSET_STREAM_SLOTS, (unsigned long)play->xf_hz);
}
#endif
