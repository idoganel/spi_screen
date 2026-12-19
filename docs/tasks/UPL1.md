# Task UPL1: No 2.6 s stall at the end of a Wi-Fi pack upload

**Starting point:** latest commit. Read first: `AGENTS.md`, `docs/TODO.md` item 3, `assets/asset_http.c/.h`, `assets/asset_pack.c` (`asset_crc_update`, `asset_pack_crc32`, `asset_pack_open`), `platform/cc35xx/web.c` (the `ASSET_HTTP_PACK` path), `platform/cc35xx/asset_service.c` (`asset_service_poll`, operations 1-3), `asset_player_receive_begin/finish` and `asset_player_retain_commit` in `platform/cc35xx/asset_player.c`, `platform/cc35xx/bringup.h` (task priorities), and the host tests that cover `asset_pack` and `asset_http`.

**Boundaries:** no git writes, no COM ports, no flashing, no network, never open `secrets/`. `third_party/` and `C:/ti/` are read-only. `assets/` is shared with the simulator: plain C, no TI or OS headers there.

## Problem (board, 2026-12-19, image `0.6.0.6`)

After a 6.3 MB `tools/packpush.py` upload, the LED task (priority 7) got no CPU for 2,622 ms. The finish step runs `asset_pack_open()` in the console task (priority 8). For a 6.3 MB pack that is about 12.6 MB of CRC work: the whole-pack CRC, then every entry's CRC. Both use a 4-bit table (two lookups per byte), reading PSRAM. The play afterwards was clean. LVGL is paused during an upload, so only the LEDs show the stall, but the upload reply also arrives that much later.

## Goal

Make the end of an upload cost the console task only a short time (target: under 50 ms for a 6.3 MB pack), with the same integrity checks as today, and show the before/after on the board with numbers.

## Deliverables

1. **CRC while receiving.** In the HTTP task (priority 1), update the whole-pack CRC (with the CRC field at offset 28 treated as zero, as `asset_pack_crc32` does) as each chunk is copied in `asset_http_write`. Also update each entry's CRC: the entry table arrives first and entries are contiguous in table order (`asset_pack_open` checks `offset == end`), so the writer can track the current entry. Hand the results to the finish step so `asset_pack_open` does not read the data again for CRCs. Keep the plain `asset_pack_open(pack, data, size)` behaviour unchanged for every other caller (restore after reset, flash store, xflash, simulator): add a variant or an optional argument with the precomputed CRCs, and check that they still match the header and entry fields. A pack with a corrupted byte anywhere must still be rejected with the same error as today. Handle chunks that split the header, the table or an entry boundary anywhere.
2. **Faster CRC.** Replace the 4-bit table with a byte-wise table (or slicing-by-4 if you measure that it is worth its size), so the receive path stays cheap. Results must be bit-identical (same polynomial, init and final XOR). Say where the table lives (flash/DTCM) and its size.
3. **Timing.** Add `finish_ms` (time the finish step held the console task, measured on a microsecond hardware timer, not the 1 ms tick) and `crc_ms` (total time spent in the receive-side CRC) to the JSON the board returns for an upload. Use the same timer the LED task uses for `max_gap_us`.
4. Measure on the host: the CRC speed of the old and new implementation (MB/s for the same buffer) in a host test or tool output, and report it.
5. Anything else in the finish step that walks the whole pack (block descriptor walk, `asset_audio_validate`, `asset_player_retain_commit`): estimate its cost for a 6.3 MB pack with 300 frames and say whether it needs work. Change it only if it is a clear cost and the change is small.

## Tests and docs

- Host tests (`/W4 /WX`): byte-wise CRC equals the old one on random buffers and sizes; the streamed CRCs equal `asset_pack_crc32` and each entry CRC for every chunk size from 1 to a few KB and for random split points; a corrupted byte in the header, the table, any entry or the last byte is rejected; an upload with the wrong precomputed CRC is rejected.
- `docs/TODO.md` item 3: replace the options with what was done and leave the board measurement as the open checkbox.
- `docs/ROADMAP.md`: add a `UPL1` row in the right section, status "Implemented, board check pending".

## Acceptance

- [ ] `scripts/check.ps1` passes; 0 warnings in our files.
- [ ] `scripts/build-fw.ps1 -Unsigned -MakeVariables "CC35_DEMO=1 CC35_FLASH_MB=16 VERSION=0.6.0.7"` builds if the sandbox can read the asset pack; otherwise say so and build what you can.

## Final message

1. Files changed. 2. Design: where each CRC is computed now and how the finish step uses it. 3. Host CRC speed old vs new, expected receive-side cost per MB, expected `finish_ms` for 6.3 MB. 4. Test and build results, and what was not run. 5. Exact board steps to compare before and after (LED `max_gap_us` around an upload, `finish_ms`, upload time). 6. Risks.
