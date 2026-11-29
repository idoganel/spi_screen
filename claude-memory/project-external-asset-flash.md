---
name: project-external-asset-flash
description: "Video asset packs go on an external 1.8 V Winbond SPI NOR on its own SPI0 bus (VIO2 GPIO26-29): W25Q12PWSSIM first, then W25Q256JWFIM"
metadata:
  node_type: memory
  type: project
  originSessionId: 617a4c88-d401-4e42-9938-3f18ac59b873
  modified: 2026-11-22T08:47:14.103Z
---

As of 2026-11-20 the owner wants video asset packs stored on an external SPI NOR chip,
not in the CC35xx code flash (whose P2 store slot is only 1.31 MB). The first prototype was an ISSI
IS25LP032 breakout (3.3 V, photo docs/external_flash.jpeg), since dropped for 1.8 V parts.

**Parts chosen (2026-11-22):** the owner has a W25Q12PWSSIM (SOIC-8, 16 MiB, JEDEC EF8018) to bring up
first, then a W25Q256JWFIM (SOIC-16, 32 MiB, EF8019, powers up in 3-byte mode). Both are 1.8 V with QE=0,
so /WP and /HOLD need pull-ups. X1 uses only the first 16 MiB; the upper half of the 256 needs a later
task (4-byte opcodes or the Extended Address Register). Pinouts are in docs/hardware.md.

**Why:** bigger asset store; the external chip is not the XIP code flash, so erasing it should not
mask interrupts (unlike the 47.6 ms internal-flash erase that killed audio in FR1).

**Owner requirement (2026-11-21):** the flash gets its own SPI bus (SPI0), never shared with the LCD
on SPI1. The LCD is wire-rate bound, and the owner wants the next animation fetched while one plays at
full speed. The owner is also moving the EC11/QDEC to VIO2 (task Q1).

**How to apply:** the pin plan is settled: SPI0 on VIO2 GPIO26-29, wired straight to the 1.8 V part (X1).
The board with PSRAM is the test board; the no-PSRAM board does not boot current images.
See [[project-dryer-fan-lvgl]].
