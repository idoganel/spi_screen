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

## 2. Retained PSRAM pack: doom #13 confirmed in code, not yet on this board

- **When / task:** 2026-11-18, P1 (implemented offline; board confirmation pending).
- **Scenario:** keep the uploaded asset pack in PSRAM across `RESET` so it does
  not have to be uploaded again.
- **Limit:** reference #13 applies unchanged: the boot chain rewrites the first
  4 KiB of PSRAM and low DRAM on every reset, and `Power_reset()` (RSTCTL.SOCAON)
  is invisible to `PowerWFF3_getResetReason()`. PSRAM is write-back cached with
  only a full-cache flush (`DCacheFlush()`, no range operation, SDK `dcache.h`),
  so dirty pack/header lines are lost at reset unless flushed first.
- **Cost:** 64 bytes of PSRAM (retained header), one cache flush before and after
  each header write, and a full CRC validation of the retained bytes on every
  boot that finds a committed header (the header alone is not trusted).
- **What we did:** `.asset_psram_hdr` (0x60001000, 64 B) and `.asset_psram`
  (0x60001040) are NOINIT in `cc35xx_freertos.cmd`; `tools/fw_audit.py` rejects
  a build where either appears in a boot zero-init/copy record or is not
  UNINITIALIZED/NOLOAD. Pack data is flushed before the header that vouches for
  it; every uploader invalidates the header before the first pack byte.
- **Evidence:** the code and map (`build/fw/spi_screen.map`, copy-table
  records exclude the retained range), host tests `asset_retain`. The
  doom measurement (`WADFLASH WARM ok`, only page 0 differing) is the only
  hardware evidence so far; this project's board test is in `docs/tasks/P1.md`.
- **Wish:** same as #13: a documented list of RAM/PSRAM ranges the boot ROM/BL2
  touch on watchdog and fault resets, not only on `Power_reset()`.

## 3. The SDK's whole-D-cache flush must run with interrupts masked

- **When / task:** 2026-11-18, P1 board test (board #2X, Wi-Fi image).
- **Scenario:** flush the D-cache so the retained PSRAM pack header reaches the PSRAM array (PSRAM is write-back cached; `driverlib/dcache.h` only offers whole-cache flush/invalidate).
- **Limit:** calling `DCacheFlush()` with interrupts enabled while Wi-Fi is active hung the board solid (console and HTTP dead): once at the start of a `POST /pack` upload, once in `RESET` right before `Power_reset()`. The SDK's own XMEM users and doom_cc35 always call it under `HwiP_disable()`/`HwiP_restore()` (doom `docs/udma.md`); the TRM/driverlib don't state the requirement.
- **Cost:** two board hangs and reflashes during review.
- **What we did:** one wrapper, `cc35_cache_flush()` in `platform/cc35xx/bringup.c`, masks interrupts around `DCacheFlush()`; every caller (retain begin/commit/forget, `RESET`) uses it. No raw `DCacheFlush()` calls remain.
- **Evidence:** board #2X 2026-11-18: hang reproduced on upload and on `RESET`; with the wrapper, uploads (730–740 KB/s) and `RESET` → `ASSET RESTORED ... ms=600` work.
- **Wish:** documented interrupt/ordering rules for the D-cache maintenance functions.

## 4. Toolbox 4.3.23 linker FLASH_SIZE ignores vendor-specific storage

- **When / task:** 2026-11-18, P2 offline builds; also documented in doom's
  `docs/hardware.md` flash-layout section (not its chip-limits #8).
- **Scenario:** reserve 1,280 KiB with `memory.vendor_specific_max_size_kb`
  for a persistent opaque pack, keeping TI BL2/WSOC/NVS/keys and OTA disabled.
- **Limit:** generated `ti_flash_map_config.c` correctly moves the app to
  physical `0x245000` with size `0x1bb000`, but generated
  `ti_build_linker.cmd.toolbox` still defines `build_linker_toolbox_FLASH_SIZE`
  as `0x2fb000`. Using that stale define would let the linker accept an image
  larger than the actual app slot.
- **Cost:** a fixed board-layout constant in the application linker command
  file; no runtime cost. Reserving the store reduces signed payload capacity
  to 1,806,336 B, and both builds use a short built-in fallback pack.
- **What we did:** explicitly constrain FLASH + FLASH_INT_VEC to `0x1bb000`;
  audit that span against the generated physical slot and signed payload
  budget, require >=64 KiB signed headroom, and check exact vendor/NVS/key/app
  addresses in the audit and boot-time storage adapter before opening XMEM.
- **Evidence:** `build/fw/syscfg/ti_flash_map_config.c`,
  `build/fw/syscfg/ti_build_linker.cmd.toolbox`, linker map, `memory.json`,
  `firmware/cc35xx/cc35xx_freertos.cmd`, `tools/fw_audit.py`.
- **Wish:** derive the linker FLASH_SIZE from the same app-slot calculation
  as the generated physical flash map.
