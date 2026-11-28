#ifndef ASSET_XFLASH_H
#define ASSET_XFLASH_H
#include <stdbool.h>
#include "asset_runtime.h"
#include "asset_stream.h"
#include "asset_xstore.h"

/* X2: the asset pack on the external SPI NOR flash (`ASSET SRC xflash`). Glue between
 * the portable store/stream code in assets/ and the X1 driver, the console, the FreeRTOS
 * producer task and the LCD band buffers. Console task context only, with LVGL paused
 * (the same rules as every other ASSET command). Only built when CC35_XFLASH=1. */

typedef struct { uint32_t size, count, crc, sequence, capacity; } asset_xflash_summary_t;
/* Called for each entry by asset_xflash_list(): the same record ASSET LIST prints. */
typedef void (*asset_xflash_entry_printer_t)(const asset_entry_t *entry, const uint32_t codecs[4], uint32_t payload);

int asset_xflash_selected(void);
void asset_xflash_deselect(void);
/* ASSET SRC xflash: open the store (envelope + header + manifest checks). 0 on success;
 * otherwise prints `ASSET SRC xflash refused reason=<...>` and returns -1. */
int asset_xflash_select(void);
/* Reopen the selected store for LIST/PLAY (the flash may have changed behind our back).
 * 0 on success; otherwise prints the reason, deselects and returns -1. */
int asset_xflash_summary(asset_xflash_summary_t *summary);
/* Entry `index` with its codec histogram (skip/lz4/raw/adpcm) and payload bytes. */
int asset_xflash_entry_stats(uint32_t index, asset_entry_t *entry, uint32_t codecs[4], uint32_t *payload);
void asset_xflash_xinfo(void);                       /* ASSET XINFO */
int asset_xflash_verify_command(void);               /* ASSET VERIFY: 0 when the CRC matches */
uint32_t asset_xflash_capacity(void);                /* 0 when no usable flash */

/* ASSET LOAD ... xflash. begin invalidates the store and takes the flash (prints the
 * reason and returns -1 when it cannot); chunks go to the upload's sink; finish validates
 * and commits, then gives everything back. abort is for a load that never got going. */
typedef struct {
    asset_xstore_result_t result;
    const char *reason;           /* NULL on success */
    unsigned status;              /* ASSET DONE field: 0 ok, else an asset_error_t code */
    uint32_t xf_hz;
} asset_xflash_done_t;
int asset_xflash_upload_begin(uint32_t size, uint32_t crc, asset_upload_t *upload);
void asset_xflash_upload_finish(const asset_upload_t *upload, asset_xflash_done_t *done);
void asset_xflash_upload_abort(void);

/* ASSET PLAY <id> [loops] on a VIDEO in the store: find, then begin (prefill the ring),
 * then per frame next/release, then end. */
typedef struct {
    asset_xentry_t entry;
    uint32_t loops, prefill_us, prefill_bytes;
    uint32_t underruns, stall_us_max;
    uint32_t read_us, bytes_read, xf_hz;
} asset_xflash_play_t;
asset_xflash_play_t *asset_xflash_play_state(void);
int asset_xflash_play_find(const char *id, asset_entry_t *entry, asset_xflash_play_t *play, bool noaudio);
int asset_xflash_play_begin(asset_xflash_play_t *play, uint32_t loops);
/* Blocks until the next frame is in the ring; fills `view` for asset_video_begin().
 * Nonzero when the producer failed (nothing more will arrive). */
int asset_xflash_play_next(asset_xflash_play_t *play, asset_entry_t *view);
void asset_xflash_play_release(void);
/* Drains the producer (also after an error or an abort), frees the ring, restores the
 * flash clock, and returns the stream's failure (0 = none). */
int asset_xflash_play_end(asset_xflash_play_t *play);
/* ` underruns= stall_us_max= prefill_ms= flash_kbs= flash_need_kbs= ring_slots= xf_hz=` */
void asset_xflash_play_format(const asset_xflash_play_t *play, uint64_t elapsed_us, char *out, size_t capacity);
#endif
