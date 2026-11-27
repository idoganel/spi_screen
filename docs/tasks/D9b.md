# Task D9b: Benchmark metrics upgrade (per-frame fps, timeline, CPU per task, A/B/A runner, real clip)

**Starting point:** latest commit. You run in a git worktree and you're the only agent editing it. Read first:

- `AGENTS.md` (all rules)
- `docs/benchmark-experiments.md`, especially "Method audit" (items A1–A9 are this task) and the head-to-head results
- `docs/benchmark-results.md`, `docs/hardware-profile.md` (SYS LOG, SYS STATS, SYS CPU, SYS MEM, and their cost), `docs/assets.md` (the `ASSET PLAY` line), `docs/build-here.md` (incremental build)
- Code: `tools/benchrun.py`, `tests/fw/test_benchrun.py`, `common/sys_metrics.{c,h}`, `tests/test_sys_metrics.c`, `platform/cc35xx/sys_stats.{c,h}`, `platform/cc35xx/asset_player.c`, `platform/cc35xx/av_player.c`, `platform/cc35xx/ota/ota_verify.c`, `common/ota/siv_ota.c`, `platform/cc35xx/wifi.c` (`WIFI STATUS`), `platform/cc35xx/bringup.h` (task priorities), `tools/assetpack.py`, `tools/packpush.py`

## Why

The owner benchmarks the CC35xx for a client who needs video at 30 fps (29 is acceptable). The first head-to-head (V1–V4) showed that per-second and per-play fps stay at 29–31 even when 60–90 frames per run are dropped. The player catches up after a late frame, so averages hide the stutter. The owner cares about jitter and scattered long gaps. We also can't yet say *what* causes each long gap, or which task uses the 80–89% CPU. This task makes the measurements show that, without changing what is measured.

## Boundaries

- No git writes, no hardware, COM ports, flashing, probe or network. Never open `secrets/`. Tests use fake fixtures and recorded transcripts. `third_party/`, doom_cc35 and `C:/ti` are read-only. AGENTS rule 9.
- Don't edit `docs/ROADMAP.md`, `ui/`, `sim/`, `config/`, or the two plan files at the repo root.
- **Measurement must not perturb the result.** No printing in per-frame or per-chunk paths. Per frame: at most a timestamp read (already taken today), a few integer updates and one ring store. State and justify the cycle cost of every hot-path addition. Dump buffers only after a run, on command.
- Firmware memory: the `CC35_SIV_OTA=1` product image is ~6 KB under the 64 KiB headroom floor (accepted test exception); keep code growth small and report it. Don't add DMEM/DTCM buffers beyond a few hundred bytes. Large buffers (the timeline) go in PSRAM: CPU writes only, never DMA.
- Keep existing console fields, names and order. Append new fields only.
- The experiment flags `CC35_HSM_BLOCKING` and `CC35_MEDIA_PRIO` must keep working, defaults unchanged.

## Deliverables

### 1. Per-frame gap statistics (audit A1)

- Per `ASSET PLAY` (and the AV path if it shares the code): frame-gap count, min, mean, max, and percentiles p50/p95/p99 from a histogram fine enough to separate 33 from 34 ms. For example 100 µs bins over 20–80 ms plus under/overflow bins, or a log scale; justify the choice. Add the standard deviation (sum and sum of squares in 64-bit), and counts over 50,000 µs (exists as `over50`) and over 66,667 µs.
- Append to the `ASSET PLAY` line, for example `gap_us_min= gap_us_avg= gap_us_p50= gap_us_p95= gap_us_p99= gap_us_max= gap_us_sd= over66=`. The host derives fps from them: mean = 1e6/avg, p5 = 1e6/p95, p1 = 1e6/p99, min = 1e6/max.
- Portable accumulator in `common/` with a host test: exact values on synthetic gaps, bin edges, reset, overflow.

### 2. Timeline trace (audit A2)

- A PSRAM ring of compact records (for example 8 bytes: 32-bit timestamp at the existing 125 kHz or µs clock, 8-bit type, 24-bit value) covering at least 60 s at 30 fps plus OTA events.
- Record types: frame done (value = gap µs), late frame, OTA chunk received, chunk verify start/end (value = µs), HTTP read size, audio underrun, LCD timeout. Pick the set that answers "what happened just before a long gap"; keep each record to one store.
- Commands: `TRACE ON|OFF|RESET` and `TRACE DUMP`, which prints the records compactly (hex or base64 lines with a checksum per line) so a 60 s trace dumps in a few seconds at 115,200 baud. State the size and time. Tracing off by default; the benchmark turns it on per run.
- `benchrun` saves the decoded trace as `<run>-trace.csv` and adds a report section: for each gap over 50 ms, the events in the preceding 100 ms (counts by type).

### 3. Reporting that doesn't starve (audit A3, A4)

- The SYS sampling and logging work (1 Hz SYS line, 10 Hz fan sample) must keep running under 100% load: raise its priority above the media tasks (or move the sampling into a timer) and keep its work short. Measure and report its CPU with `SYS CPU task=sys_log` before and after.
- `benchrun` captures `SYS CPU` at the end of every run (after the window, before reset). It writes the per-task percentages to the CSV and summary, and a report table of the top tasks per scenario.

### 4. Wi-Fi conditions per run (audit A5)

- `benchrun` records `WIFI STATUS` (RSSI, channel, rx_packets, rx_failed and the stats lines) at the start and end of every run and reports RSSI per run.

### 5. A/B/A head-to-head runner (audit A5, A6)

- `tools/bench_ab.py`: takes named variants (each a `-MakeVariables` string), an order (default A B A B, or an explicit list), the scenario list and benchrun options. For each step it builds (`scripts/build-fw.ps1`; accept the known 64 KiB headroom audit failure only for the SIV product image, detected by its exact message), flashes (`scripts/flash.ps1 -Serial <serial>`), waits for boot, joins Wi-Fi with retries (`tools/wifi.py`), checks `BENCH INFO` matches the variant's flags, and runs benchrun into `build/bench/<session>/<step>-<variant>/`. Hardware steps run only when invoked on the board (you can't run them). Provide `--dry-run` that prints every command.
- `tools/bench_compare.py`: reads several benchrun output dirs and writes a markdown head-to-head table per scenario and cap. Columns: dropped (over 50 ms) and over 66 ms per run; per-frame fps mean/p5/p1/min; jitter; per-second fps min/mean (from SYS frame counters, only seconds fully inside a play, as in `docs/benchmark-experiments.md`); late; worst decode; verify KB/s; peak CPU; audio underruns; fan deviation; RSSI. Regrade with the current `benchrun.grade()`. Mark repeated variants (A/B/A) so drift is visible: the same variant's spread between its first and last step.
- Host tests with fixture directories.

### 6. Real clip support (audit A7)

- `tools/assetpack.py build` gains `--start <s>` (seek before encode) next to `--seconds`, so a section of a local video file can be cut and encoded. The owner supplies the file; never download anything. Document the command in `docs/demo-assets.md` or `docs/assets.md`, with the PSRAM size limit for a pack.

### 7. Docs

- `docs/benchmark-experiments.md`: a "Metrics (D9b)" section with field definitions, the pass rule proposal (per-second fps ≥ 29, gap p99 ≤ 40 ms, 0 gaps over 66 ms; owner to confirm) and how to read the trace section. Don't change the existing result tables.
- `docs/hardware-profile.md`: new SYS/TRACE fields and costs. `docs/assets.md`: the extended `ASSET PLAY` line.
- `docs/tasks/D9b-board-handoff.md`: board commands in order. Build, flash and join once; check `TRACE` and the new `ASSET PLAY` fields on one play; then a short A/B/A of V1 (`CC35_SIV_OTA=1`) vs V3 (`CC35_SIV_OTA=1 CC35_MEDIA_PRIO=1`) with `--scenarios B2 T1 T2 --caps 250`; expected outputs and run time.

## Acceptance criteria

- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` passes with the new tests
- [ ] `scripts/build-fw.ps1 -Unsigned -MakeVariables CC35_SIV_OTA=1`, the default product, `CC35_MEDIA_PRIO=1` and the lite `CC35_OTA_LITE=1 CC35_SIV_OTA=1 OTA_LITE_VARIANT=B VERSION=0.1.0.0` link with 0 warnings in our files. Report image, DMEM, DTCM and PSRAM deltas (memmap). Signed builds may not be possible in your sandbox; say so.
- [ ] Offline: `benchrun --help`, a fake-board run producing the new report sections, `bench_ab.py --dry-run`, `bench_compare.py` on fixtures, `assetpack.py build --start` on a generated test video
- [ ] Per-frame hot-path cost stated in cycles with the reasoning

## Final message format

1. Files added or changed
2. Design choices: histogram resolution, trace record format and dump speed, SYS task priority change and its cost, A/B/A runner flow
3. Numbers: builds (image, DMEM, DTCM, PSRAM deltas), test count, hot-path cycles, trace size and dump time
4. Commands run with results
5. Board steps (or point to the handoff) and expected total run time
6. Risks, not verified, follow-ups
