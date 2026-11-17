# Plan: LVGL display POC (dryer fan)

## Goal

Prove that a CC35xx can run a smooth LVGL UI on a 240x240 ST7789, and find the fastest way to move pixels on this chip. The same UI code runs in a Windows simulator, so screens can be designed without flashing.

## Hardware

- **Board #2X:** LP-EM-CC35X1ET LaunchPad with the ET die (stacked 8 MB PSRAM), external flash **IS25WJ032F** (4 MB), activated with the SDK example key (every image must be signed). App UART = COM17 (XDS110, GPIO5/6), aux = COM18. Same image configuration doom_cc35 uses for this board: `CC35_HAVE_PSRAM=1 CC35_FLASH=IS25WJ032F`.
- **Display:** 240x240 ST7789 module **with a CS pin**, already proven on this board with doom_cc35's wiring (SPI mode 0):

| Signal | GPIO | Function |
|---|---|---|
| SCLK | 14 | spi1_clk |
| MOSI | 13 | spi1_mosi |
| CS | 12 | spi1_cs1 |
| DC | 15 | GPIO |
| MISO | 33 | spi1_miso, not connected (SDK requires one) |
| RES | 18 | GPIO |
| BLK | 3V3 | always on |

- 240x240 panels use a 240x320 controller RAM: rotations that flip Y (MADCTL MY) need `y_offset = 80`, rotations with MV+MY need `x_offset = 80`. IPS modules usually need inversion ON. All of these stay runtime-adjustable over the console.

## Pixel transport: the question this POC answers

A full frame is 240x240x2 = 115,200 B, about 23 ms on the wire at 40 MHz (SPI1 maximum). LVGL renders in partial bands and only redraws changed areas.

Known chip facts (doom_cc35 `docs/chip-limits.md` #3, #10):
- 16-bit SPI DMA from **DTCM** zeroes every other word. 8-bit and 32-bit DMA from DTCM are correct.
- DMEM (DMA-safe and used for DMA so far) runs at 80 MHz; DTCM runs at 160 MHz. LVGL's software renderer writes every pixel into its draw buffer, so buffer memory speed matters.
- ST7789 wants each pixel high byte first. On the little-endian M33, RGB565 in memory is low byte first, so 8-bit frames need byte-swapped data; 16-bit frames send native RGB565 correctly.
- The host DMA advertises "payload transformation (byte swap)" (TRM 11.1), but the `CHnTCTL.ENDIANESS` field is listed as reserved, and a byte swap does nothing at 8-bit word size. Not used for now.

Transport modes to build and measure:

| Mode | Draw buffers | SPI frames | Byte order | Extra CPU pass |
|---|---|---|---|---|
| `dtcm8s` | DTCM | 8-bit, DMA straight from DTCM | LVGL renders `LV_COLOR_FORMAT_RGB565_SWAPPED` | none |
| `dtcm8c` | DTCM | 8-bit, DMA straight from DTCM | LVGL renders RGB565, `lv_draw_sw_rgb565_swap()` before flush | one swap pass in DTCM |
| `dmem16` | DMEM | 16-bit, DMA from DMEM | native RGB565 | none (baseline, proven in doom_cc35) |

Measured per mode: LVGL render time per frame, flush/wire time, FPS and CPU load (LVGL sysmon), on the same UI scenes.

## Software layout

| Path | Contents |
|---|---|
| `third_party/lvgl/` | LVGL v9.6.0, vendored, read-only |
| `config/lv_conf.h` | shared LVGL config |
| `ui/` | shared UI (fan screen, demo animation), LVGL only |
| `sim/` | Windows simulator (LVGL Windows driver), headless screenshot mode for tests |
| `platform/cc35xx/` | ST7789 driver (adapted from doom_cc35), LVGL port, console |
| `firmware/cc35xx/` | makefile, SysConfig, linker command file, app entry |
| `scripts/` | `check.ps1` (host build + tests), `build-fw.ps1`, `flash.ps1` |

## OTA graphics and video assets (later phase)

Goal: send new images, animations and short video clips to the device over Wi-Fi, store them, and show them in the UI without reflashing firmware. This is asset delivery, separate from SDK firmware OTA.

Constraints already known from doom_cc35 (board #2X, same chip):
- **No flash writes while the radio runs** (doom chip-limits #7): the SDK flash driver shares the secure uDMA bank with the Wi-Fi HIF. A download must be staged in **PSRAM** (8 MiB on #2X), verified, then committed to flash after the radio stops (doom used a NOINIT handoff + software reset and committed early in boot).
- **Host DMA can't read PSRAM or flash**, and PSRAM is slow (doom #2): assets are decoded/copied by the CPU into the DTCM draw bands (fine: LVGL's image draw is a CPU copy/blend anyway).
- **Flash space:** 4 MiB total; the app is ~0.3 MiB now. doom reserved a ~1.4 MiB vendor-specific region for its WAD with A/B settings sectors; an asset store fits the same scheme. Enabling SDK firmware OTA as well halves the app slot (doom: 1.07 MiB slot with OTA + PSRAM), still enough for this app.
- **Wi-Fi transfer:** doom_cc35 has a working Wi-Fi stack, HTTP setup page and upload path (`wifi.c`, `web.c`, `wadupload.c`) to reuse; expect ~100 KB/s+ upload, so a 1 MB pack takes ~10 s.
- **Video size:** a raw 240x240 RGB565 frame is 115,200 B; 10 s at 20 FPS raw is 23 MB, far too big. Video needs compression: candidates are LVGL's LZ4/RLE-compressed binary images per frame, delta/RLE frames of only changed rectangles, GIF (`LV_USE_GIF`) for small animations, or MJPEG (`LV_USE_TJPGD`), each measured for decode speed on the M33 and size. Full-screen playback is capped at ~38 FPS by SPI anyway (`docs/benchmarks.md`).

Asset pack format (to design in A1): manifest (id, type, size, format, CRC32, version), LVGL-ready payloads, whole-pack CRC, A/B slots so a power cut during an update keeps the old pack.
