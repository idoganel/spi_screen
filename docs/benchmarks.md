# Board benchmarks

Board #2X (CC35x1E ET, 160 MHz), SPI1 at 40 MHz, 240x240, LVGL 9.6.0, two
34-row draw buffers (16,320 B each). **No panel attached** during these runs:
SPI timing is real, pixels were not checked by eye. Each row is `LV BENCH 10`
(10 s per mode after a 256 ms warm-up). `render_us` excludes flush/wait time;
`wait_us` is time blocked waiting for the previous band's DMA.

## 2026-11-17, F2 image

### Default build (`LVGL_OPT=-Oz`, `LVGL_FAST_MEM=1`)

| Scene | Mode | FPS | render µs | wait µs | swap µs | LVGL task busy |
|---|---|---:|---:|---:|---:|---:|
| fan | **dtcm8s** | **54.5** | 12,313 | 566 | 0 | 82.6% |
| fan | dtcm8c | 54.1 | 12,332 | 567 | 153 | 83.1% |
| fan | dmem16 | 52.4 | 12,826 | 537 | 0 | 85.7% |
| full | **dtcm8s** | **38.2** | 7,513 | 16,607 | 0 | 36.5% |
| full | dtcm8c | 36.4 | 7,515 | 16,605 | 1,269 | 39.4% |
| full | dmem16 | 36.3 | 9,349 | 14,953 | 0 | 45.7% |

Fan scene: ~2.9 bands and ~13.8 KB per frame. Full scene: 8 bands, 115,200 B
per frame (wire theory 23.0 ms = 43.4 FPS ceiling).

### Build variants (dtcm8s)

| Build | fan FPS | fan render µs | full FPS | full render µs | image |
|---|---:|---:|---:|---:|---:|
| `-Oz`, FAST_MEM=0 | 52.2 | 13,317 | 37.3 | 8,469 | 286,472 B |
| `LVGL_OPT=-O2`, FAST_MEM=0 | 52.6 | 13,300 | 37.8 | 7,730 | 356,584 B |
| `-Oz`, FAST_MEM=1 (default) | 54.5 | 12,313 | 38.2 | 7,513 | 287,736 B |

### Findings

- **dtcm8s is the best mode** in both scenes: +4% FPS on the fan scene and +5%
  on full frames over dmem16. Rendering into DTCM is ~20% faster than into
  DMEM on full frames (7.5 vs 9.3 ms), and 8-bit frames avoid the 8/16-bit
  switch. LVGL's native `RGB565_SWAPPED` rendering costs nothing extra; the
  CPU swap pass (`dtcm8c`) costs ~1.3 ms per full frame.
- **Full frames are wire-bound** (wait 16.6 ms of a 26 ms frame). Only a
  faster bus would help; 40 MHz is SPI1's maximum.
- **The fan scene is render-bound**: ~12 ms of CPU for ~14 KB of changed
  pixels (~140 cycles/pixel). Compiler level barely matters and CRAM
  placement gives 7%, so the cost is in what the scene draws (anti-aliased
  arcs, 48 px font redraws, the fan icon), not in memory or code fetch.
  Profiling which draw tasks dominate is the next step.
- Memory at runtime: LVGL pool high-water 7,900 / 65,536 B; LVGL task stack
  min free 9,184 / 12,288 B; console stack min free 2,720 / 4,096 B; RTOS heap
  free 12,056 B; DTCM free 11,751 B.
