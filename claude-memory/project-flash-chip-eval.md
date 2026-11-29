---
name: project-flash-chip-eval
description: "Main-flash choice for board #2X - W25Q12PW fitted 2026-11-29, PY25Q256LC under consideration; SDK erases 4 KiB sectors with interrupts masked, so sector-erase time = stall"
metadata:
  node_type: memory
  type: project
  originSessionId: 021cb8e9-b58e-4f89-ab8d-fe3fff0ecb79
  modified: 2026-11-29T00:04:06.773Z
---

Owner, 2026-11-28/29: the LaunchPad's 4 MB IS25WJ032F main flash is being replaced by the 16 MB Winbond **W25Q12PW** (the part used before on the external SPI0 bus). The owner is also considering the Puya **PY25Q256LC** (32 MB), because its typical sector erase is shorter. Their comparison is `spi_nor_flash_comparison.md` at the repo root. It came from ChatGPT and the datasheet numbers are unverified (sector erase typ/max: PY25Q256LC 20/240 ms, W25Q12PW 30/400, IS25WJ128F 90/300, PY25Q128LA 50/240, MX25U12843G 35/400).

Facts checked in the SDK (simplelink_wifi_sdk_10_20_00_39, `source/ti/drivers/xmem/XMEMWFF3.c`, `.h`):
- W25Q12PW (0x0D) and PY25Q256LC (0x09) are both marked SUPPORTED. Both are in the Toolbox 4.3.23 flash-type list.
- Every type erases with STIG opcode 0x20 (4 KiB sector), one sector per call. PY25Q256LC uses 4-byte addresses (`0x200b0000` against `0x200a0000`).
- Per `docs/flash-radio.md`, each `FlashSectorErase` runs with interrupts disabled. So the per-sector erase time is the whole-system stall (Wi-Fi, audio, LCD): the typical value sets the total erase time and the maximum sets the worst stall.
- O1b2 measured 6.3 s/MB on the IS25WJ032F, about 24.6 ms per sector.
- O1c erases the whole 6.6 MB vendor slot before writing: about 40 s, or about 49+ s on the Winbond at 30 ms typ. Erasing only the image's sectors (1.77 MB, 434 sectors) would cut that about 3.7×, a bigger win than any chip change.

**Why:** the chip choice and erase strategy decide how long an OTA freezes the demo.
**How to apply:** measure real per-sector erase times (typical and maximum) on each part with the FR1 `FLASH STRESS` build (`CC35_FLASH_RADIO_TEST=1`) and the install's own timing before recommending a part. Propose erase-only-what-you-write regardless of the part. Related: [[project-demo-schedule]], [[project-siv-ota]], [[project-external-asset-flash]].
