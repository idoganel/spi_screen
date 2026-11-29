---
name: project-dryer-fan-lvgl
description: spi_screen repo = LVGL display POC for a custom dryer fan on TI CC35xx (CC35x1E) with a 240x240 ST7789; reuses doom_cc35 work
metadata:
  node_type: memory
  type: project
  originSessionId: 617a4c88-d401-4e42-9938-3f18ac59b873
  modified: 2026-11-17T21:36:49.895Z
---

spi_screen (started 2026-11-17, empty at start) is a proof of concept for the display of a custom dryer fan the user plans to build. Chip: TI CC35xx (LP-EM-CC35X1/ET LaunchPads), the same chip as the user's earlier project at C:\Users\ido42\Documents\Repos\doom_cc35 (DOOM port with a working ST7789 SPI1+DMA driver at 40 MHz, pin map, chip-limits log in docs/chip-limits.md). New panel: 240x240 ST7789. UI library: LVGL.

Wi-Fi for experiments: temporary guest network "Tira" (WPA2, ch 12, needs EU regulatory domain); credentials copied from doom_cc35/secrets/wifi_tira.json to spi_screen/secrets/wifi.json (git-ignored). The owner explicitly allowed Claude to read/use them (2026-11-17); Codex still must not open secrets/. Owner chose PSRAM-only asset storage for now and LZ4 compression.

**Why:** doom_cc35 already solved the SPI/DMA/memory quirks; reuse rather than rediscover.
**How to apply:** read doom_cc35/docs/hardware.md, docs/chip-limits.md and platform/cc35xx/st7789.c before designing display code; follow that repo's AGENTS.md conventions (Bitdefender-friendly tooling, C11, module prefixes) unless told otherwise.
