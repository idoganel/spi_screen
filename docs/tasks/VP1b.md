# Task VP1b: Custom LZ4 decoder as the product default (within headroom), gap metric fix, rejected-mode cleanup

**Starting point:** latest commit. You run in a git worktree and you're the only agent editing it. Read first: `AGENTS.md`, `docs/tasks/VP1.md`, `docs/benchmark-experiments.md` (the VP1 sweep and A/B/A sections, 2026-11-28), `assets/asset_lz4.{c,h}`, `assets/asset_pack.c`, `tests/test_asset_lz4.c`, `platform/cc35xx/asset_player.c`, `common/sys_metrics.{c,h}`, `platform/cc35xx/video_prefetch.c`, `platform/cc35xx/st7789.c`, `firmware/cc35xx/makefile`, `tools/fw_audit.py`, `config/lv_conf.h` (`LV_USE_LZ4 1`, `LV_USE_LZ4_INTERNAL 1`), `docs/memory-map.md`.

## Why (board results, 2026-11-28)

- `CC35_LZ4_FAST=2` (custom M33 decoder) decodes 4× faster on the synthetic clip and 2.6× faster on the owner's real 4-bit clip. With the real clip plus a 250 KB/s OTA, peak CPU fell from 99.5% to 77% and verify rose from 135 to 227 KB/s. The output CRC is identical, and the owner watched it ("very smooth"). The owner approved it as the default.
- It costs about +1,372 B of flash because it keeps the bundled `LZ4_decompress_safe` as an edge-case fallback. The default product has only **288 B** of headroom (signed 1,740,512 B, headroom 65,824 B against the 65,536 B floor).
- Rejected on the board: `CC35_VIDEO_XFER=host16dmem` shows only the first frame on the panel while reporting every frame sent (cause not investigated). `CC35_VIDEO_PREFETCH=cpu|udma` gave no gain, and the `udma` build fails the audit with "Insufficient DMEM static margin".
- Metric artifact: a frame whose bands are all SKIP sends nothing and records no gap, so the next gap spans two slots (about 60 ms) and is counted as a drop. The owner's real clip shows 4–6 per run in both arms, even without OTA.

## Deliverables

1. **Custom decoder as the default** for the product (`CC35_OTA_LITE=0`). The lite image is unchanged (it has no LVGL LZ4).
   - Make `asset_lz4_decode` handle every valid LZ4 block itself, with the exact rejection behaviour of `LZ4_decompress_safe` on malformed input, so no fallback is needed. Keep the existing equivalence and fuzz tests, and extend them to the cases the fallback covered.
   - Find out whether anything else references the bundled LZ4: LVGL image decoders, `LV_USE_LZ4` users, the simulator. Check whether the TI linker already discards the unused parts. If LVGL needs no LZ4 at runtime (no LZ4-compressed LVGL images in `ui/` or `assets/`), propose turning `LV_USE_LZ4` off for the product and measure the flash it saves. `config/lv_conf.h` is shared with the simulator. You may edit it for this, but keep the simulator building and passing, and say so in the final message.
   - The signed default product must pass `fw_audit.py` (headroom ≥ 65,536 B). Estimate from the unsigned link plus 6,848 B of signing overhead, and show the arithmetic. If it doesn't fit, report the shortfall and the candidate savings with sizes. Don't break other rules to make it fit.
   - Keep `CC35_LZ4_FAST=0` selectable as the A/B baseline (bundled decoder).
2. **Gap metric fix.** An all-SKIP frame counts as presented at its slot. Its gap is recorded from the previous presented frame's completion to the time the frame's deadline is met, so a held frame doesn't become one 66 ms gap. Apply the same rule in the trace records. Host test with a synthetic pack that contains identical consecutive frames.
3. **Rejected modes.**
   - `host16dmem`: keep the code. Make the build print a clear warning ("host16dmem: panel shows only the first frame on board #2X, 2026-11-28, not usable"). Add a short note to `docs/chip-limits.md` or `docs/software-limitations.md` only if you find the cause in the code (for example 8-bit window commands sent while the SPI is in 16-bit frames); otherwise record it as open in `docs/benchmark-experiments.md`.
   - `CC35_VIDEO_PREFETCH=udma`: make its build pass the DMEM audit (a smaller staging buffer, or share an existing DMEM buffer safely), or make the makefile refuse it with the audit reason. Keep `cpu`.
4. **Docs:** `docs/benchmark-experiments.md` (a VP1b note: the default change and its size arithmetic), `docs/memory-map.md` (regenerated), `docs/firmware.md` if it describes the LZ4 path.

## Boundaries

No git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Don't edit `docs/ROADMAP.md`, `ui/`, `sim/`, or the plan files at the repo root (`config/lv_conf.h` only as allowed above).

## Acceptance criteria

- [ ] `scripts/check.ps1` passes, including the extended LZ4 equivalence and fuzz tests and the gap-metric test
- [ ] Unsigned links with 0 project warnings: default product, `CC35_SIV_OTA=1`, `CC35_LZ4_FAST=0` (baseline), lite B. The default product's estimated signed headroom is ≥ 65,536 B, arithmetic shown
- [ ] `BENCH INFO` reports the effective decoder, and `bench_ab.py` handles the new default

## Final message format

1. Files changed
2. Design: decoder completeness and the fallback removal, the LVGL LZ4 decision, gap accounting, rejected-mode handling
3. Numbers: flash per build before/after, estimated signed headroom, decoder test counts
4. Commands run with results
5. Risks, not verified
