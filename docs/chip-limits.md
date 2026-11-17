# CC35xx chip limits

The established limits and measurements remain in the read-only
[doom_cc35 log](../../../doom_cc35/docs/chip-limits.md), especially #1, #3,
#5, #6, #9, #10 and #13. This file records findings specific to this project.
Do not treat an offline build as a hardware measurement.

## 1. 8-bit SPI DMA from DTCM works (16-bit does not)

- **When / task:** 2026-11-17, F1.
- **Scenario:** render RGB565 bands into the 160 MHz DTCM and DMA them straight
  to SPI1 without staging in the 80 MHz DMEM.
- **Limit:** 16-bit SPI DMA from DTCM zeroes alternate words (reference #3).
  **8-bit SPI DMA straight from DTCM is correct**: the owner verified the
  data is intact on an earlier test, and on board #2X (2026-11-17, F1 image)
  `LCD SRC dtcm8` and `LCD BENCH` ran without transfer errors at 40 MHz.
- **Cost:** none for the wire path. `LCD BENCH 100` on board #2X, full
  240x240 frames, 34-row double-buffered bands, 40 MHz:

  | Path | frame_us | MB/s | band fill us/frame | swap us/frame | 8/16-bit switch us |
  |---|---:|---:|---:|---:|---:|
  | dmem16 | 25,989 | 4.43 | 19,149 | 0 | 45 |
  | dtcm8 | 25,712 | 4.48 | 17,506 | 0 | 0 |
  | dtcm8c | 25,889 | 4.45 | 17,506 | 1,282 | 0 |

  The frame time is wire-bound (theory 23,040 us); band filling overlaps the
  DMA. The bench's fill is arithmetic-heavy, so its 9% DTCM advantage
  understates the memory-speed difference; F2's LVGL numbers are the real
  comparison. The CPU swap costs ~3.6 cycles/pixel, so LVGL's native
  `RGB565_SWAPPED` rendering (`dtcm8s`) is preferred over `dtcm8c`.
- **What we did:** direct DTCM DMA only for wire-order 8-bit transfers;
  native DTCM requests CPU-stage/swapped into DMEM. Dedicated linker regions
  and build audit prevent accidental 16-bit DTCM DMA or misplaced DMEM buffers.
- **Evidence:** reference #3 reports owner-confirmed 8/32-bit success;
  `platform/cc35xx/st7789.c`, portable policy tests, `build/fw/spi_screen.map`
  and `build/fw/memory.json`; board #2X console log above. Panel not attached
  during the run, so the bytes were not checked on screen here.
- **Wish:** documented, working DMA widths for every internal memory region.
