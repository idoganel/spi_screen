#ifndef ST7789_H
#define ST7789_H
#include <stddef.h>
#include <stdint.h>
#include "st7789_math.h"
#include "st7789_diag.h"
typedef struct {
    uint16_t width, height, x_offset, y_offset;
    uint8_t madctl, invert;
    uint32_t spi_hz;
} st7789_config_t;
extern const st7789_config_t st7789_panel_240x240;
const st7789_config_t *st7789_current_panel(void);
int st7789_init(const st7789_config_t *config);
int st7789_set_spi_hz(uint32_t hz);
uint32_t st7789_actual_hz(void);
uint32_t st7789_switch_us(void);
typedef struct { uint32_t windows_cmd, windows_continued; } st7789_window_stats_t;
st7789_window_stats_t st7789_window_stats(void);
void st7789_window_stats_reset(void);
void st7789_timeouts(st7789_recovery_t *state, st7789_snapshot_t *snapshot);
void st7789_timeouts_first(st7789_recovery_t *state, st7789_snapshot_t *snapshot);
void st7789_dma_status(st7789_dma_status_t *status);
/* mode: -1 status only, 0 exact boot value, 1 bounded LCD priority. */
void st7789_dma_priority(int mode, st7789_dma_priority_t *priority);
int st7789_timeout_latched(void);
void st7789_timeout_rearm(void);
int st7789_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
/* Single task owner; n counts pixels. One outstanding write; keep px alive
 * and unchanged until wait. Native = CPU RGB565, wire = high byte first.
 * DTCM wire data goes straight to 8-bit DMA; DTCM native is CPU-staged/swapped
 * into DMEM. DMEM native uses 16-bit DMA. Other sources always CPU-stage.
 * wait advances whole-pixel chunks <=16382 bytes in task context. */
int st7789_write_async(const void *px, size_t n, st7789_order_t order);
int st7789_wait(void);
#if CC35_VIDEO_PROFILE
int st7789_spi_busy(void);
#endif
#if CC35_VIDEO_XFER == 2
int st7789_hdr32_probe(unsigned bytes, void *dtcm);
#endif
int st7789_fill(uint16_t color);
/* Halfword-aligned input; supports odd pixel counts and 2-mod-4 alignment.
 * Target pair loop is CMSIS REV16 in CRAM (.TI.ramfunc, BINIT copied). */
void st7789_swap_inplace(uint16_t *px, size_t n);
#endif
