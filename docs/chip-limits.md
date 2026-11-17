# CC35xx chip limits

The established limits and measurements remain in the read-only
[doom_cc35 log](../../../doom_cc35/docs/chip-limits.md), especially #1, #3,
#5, #6, #9, #10 and #13. This file records findings specific to this project.
Do not treat an offline build as a hardware measurement.

## 1. 8-bit SPI DMA from DTCM: pending board confirmation

- **When / task:** 2026-11-17, F1.
- **Scenario:** render RGB565 bands into the 160 MHz DTCM and DMA them straight
  to SPI1 without staging in the 80 MHz DMEM.
- **Limit:** 16-bit SPI DMA from DTCM zeroes alternate words (reference #3).
  **8-bit SPI DMA from DTCM: expected to work (owner's earlier test), to be
  confirmed by `LCD SRC dtcm8` on board #2X.**
- **Cost:** unmeasured here. At 40 MHz the 115,200-byte frame needs at least
  23,040 us on the wire; a native-to-wire swap adds CPU work for `dtcm8c`.
- **What we did:** direct DTCM DMA only for wire-order 8-bit transfers;
  native DTCM requests CPU-stage/swapped into DMEM. Dedicated linker regions
  and build audit prevent accidental 16-bit DTCM DMA or misplaced DMEM buffers.
- **Evidence:** reference #3 reports owner-confirmed 8/32-bit success;
  `platform/cc35xx/st7789.c`, portable policy tests, `build/fw/spi_screen.map`
  and `build/fw/memory.json`. Actual SPI bus behavior remains untested.
- **Wish:** documented, working DMA widths for every internal memory region.
