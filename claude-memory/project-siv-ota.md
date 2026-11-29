---
name: project-siv-ota
description: "AES-128-SIV (RFC 5297, 32-byte key) firmware OTA is a fixed external requirement; chunked format chosen and ACCEPT approved 2026-11-25 (SIV2); later 16 MB TI board"
metadata: 
  node_type: memory
  type: project
  originSessionId: 021cb8e9-b58e-4f89-ab8d-fe3fff0ecb79
  modified: 2026-11-27T00:40:56.394Z
---

Firmware updates must be AES-128-SIV encrypted: an external requirement the owner cannot change (2026-11-24); a standalone demo is fine. SIV1 (whole-file, PSRAM staging) merged 2026-11-24, never board-tested.

Owner decisions 2026-11-25: RFC 5297 with a 32-byte key is right; `SIV ACCEPT` (stock TI commit path) may be enabled; we choose the file format for the local demo and it should be **chunked**, because later OTA files will be much larger and target a TI board with 16 MB internal flash. Task SIV2 (docs/tasks/SIV2.md) implements this: merged 2026-11-25, host-verified, not board-tested (docs/tasks/SIV2-board-handoff.md); SIV3 is the 16 MB board (flash part not named yet).

**How to apply:** don't propose replacing SIV with GCM/CCM. The ACCEPT approval covers the vendor-image commit with rollback flags off and same major version; HUK, SPS, rollback flags and other fuse writes still need explicit OK. Read `get_fuse_data` before and after the first accept.

The SDK comment "no I2S while the HSM is in use" (errata SYS_211) is a CC274xx advisory, absent from the CC35xxE errata SWRZ167. Board test I2S1 on 2026-11-26: 11/11 CLEAN (HSM primitives only, no real SIV verify).

**Board day 2 (2026-11-27, solved):** silent plain boot = stale product data in the OTA layout's slot-2 areas (needs `full_flash_erase --enable_ota` after any layout change); BL2 won't boot vendor major ≠ 0 with rollback off, so demo versions are 0.x; UART2 timeouts are 1 µs ClockP ticks (fixed in siv_app_read). KAT, BENCH, verify, install, trial, reject and tamper passed on the board; ACCEPT + fuse compare also passed (fuses identical). software-limitations #19-23, docs/board-day1-results.md "Day 2".

**Wi-Fi OTA (2026-11-27):** O1a (verify in product, 321 KB/s) and O1b2 (lite image `CC35_OTA_LITE=1 CC35_SIV_OTA=1` in a resized 4 MB OTA layout, BL2 160 KiB / WSOC 256 KiB slots, vendor slot 1.55 MB) work on the board: install/trial/reject/accept over Wi-Fi, fuses unchanged. Owner's minimum speed ~1 Mbit/s; a 250 KB/s cap keeps audio clean (uncapped = 1 underrun). Owner demos it Sunday 2026-11-29, then fits the 16 MB W25Q12PW for O1c (full product). Related: [[project-dryer-fan-lvgl]], [[feedback-codex-workflow]].
