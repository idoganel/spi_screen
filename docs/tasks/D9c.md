# Task D9c: Keep the default product under the headroom floor (trace build flag), derive PSRAM bench addresses

**Starting point:** latest commit. You run in a git worktree and you're the only agent editing it. Read first: `AGENTS.md`, `docs/tasks/D9b.md`, the D9b diff (`git log -p -1 572bf34`), `tools/fw_audit.py`, `firmware/cc35xx/makefile`, `firmware/cc35xx/cc35xx_freertos.cmd`, `assets/asset_runtime.h`, `docs/memory-map.md`, `docs/build-here.md`.

## Why

After D9b, the signed **default product** fails `fw_audit.py`: image 1,741,180 B in a 1,806,336 B slot leaves 65,156 B, which is 380 B under the 64 KiB floor (it passed at 1,739,328 B before D9b). The default product must pass its audit. The `CC35_SIV_OTA=1` image stays an accepted under-floor test image.

Also, D9b placed `.bench_psram` at four hand-computed absolute addresses in the linker script (one per `CC35_XFLASH`/`CC35_WIFI` combination). They silently break if a pack, ring or heap size changes.

## Deliverables

1. **Build flag `CC35_BENCH_TRACE` (0 or 1),** validated like the other flags. It compiles in the PSRAM timeline, its record calls and the `TRACE` console commands. Default: 1 when `CC35_SIV_OTA=1`, else 0. Allow an explicit override either way. With 0, record calls compile to nothing and `TRACE ...` replies `TRACE ERROR disabled`. The `.bench_psram` timeline reservation and the pack capacity return to their pre-D9b values, unless the per-play gap histogram must stay in PSRAM; then keep only that, with its size justified. Keep the per-play gap statistics on the `ASSET PLAY` line in every build. They're small and the owner wants fps in every image. If they alone push the default product under the floor, report that instead of removing them.
2. `BENCH INFO` appends `trace=0|1`. `tools/bench_ab.py` and `benchrun.py` handle `trace=0`: they skip the trace step and state it in the report, and don't fail.
3. **Derive the `.bench_psram` placement** from the existing size symbols, as the other PSRAM sections are placed: order or `RUN_START`/`end()` arithmetic, or an explicit section after `.asset_psram`. No hand-computed addresses. Add or extend an audit check (`fw_audit.py` or the memmap tool) that `.bench_psram` sits inside PSRAM, doesn't overlap the pack, the X2 ring or the heap, and that the runtime `ASSET_PSRAM_CAPACITY` matches the linker reservation.
4. Docs: `docs/hardware-profile.md` (the TRACE availability), `docs/memory-map.md` (regenerate, with before/after), `docs/build-here.md` or `docs/firmware.md` (the new flag).

## Boundaries

No git writes, no hardware, COM ports, flashing or network. Never open `secrets/`. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9. Don't edit `docs/ROADMAP.md`, `ui/`, `sim/`, `config/`, or the plan files at the repo root.

## Acceptance criteria

- [ ] `scripts/check.ps1` passes
- [ ] Unsigned links with 0 project warnings: default product, `CC35_SIV_OTA=1`, `CC35_SIV_OTA=1 CC35_MEDIA_PRIO=1`, `CC35_SIV_OTA=1 CC35_BENCH_TRACE=0`, default with `CC35_BENCH_TRACE=1`, lite `CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B VERSION=0.1.0.0`
- [ ] The default product's image is at most 1,740,800 B. Estimate from the unsigned link plus the known ~6,848 B signing overhead (1,741,180 signed vs 1,734,480 + 1,852 unsigned in D9b), and state the estimate. Claude runs the signed audit.
- [ ] No absolute `.bench_psram` addresses. The overlap audit passes on all variants above.

## Final message format

1. Files changed
2. Design: what the flag gates, PSRAM placement method, audit check
3. Numbers: unsigned size per variant, estimated signed default product and headroom, PSRAM pack capacity per variant before/after
4. Commands run with results
5. Risks, not verified
