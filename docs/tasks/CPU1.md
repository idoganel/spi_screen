# CPU1: audit the demo for clear CPU waste (report only)

## Starting point

- Latest commit on `master`. Read `AGENTS.md` (all rules), `docs/PLAN.md`, `docs/demo-qa.md` §1 (how CPU % and the task categories are measured), `docs/led-poc.md` (latest CPU tables), `docs/benchmark-experiments.md`, `docs/benchmark-results.md`, `docs/flash-radio.md`, `docs/siv-ota.md`, `docs/audio.md`, `docs/memory-map.md`, `docs/chip-limits.md`, `docs/software-limitations.md`.
- Read-only references: `C:/Users/ido42/Documents/Repos/doom_cc35/` (its `docs/chip-limits.md`), everything under `C:/ti/` (SDK sources, to see what driver calls really do: polling or interrupts, copies, busy-waits).
- Map files from a firmware build (`scripts/build-fw.ps1`, then `scripts/memmap.ps1`) are allowed and useful.

## Boundaries

- **Report only. Do not change any source, config, script or existing doc.** The only files you write are `docs/cpu-audit.md` and, if you build, files under `build/`.
- No git writes. No hardware, COM ports, flashing, debug probe or network. Never open any `secrets/` folder.
- `third_party/lvgl/` and `C:/ti/` are read-only.
- Rule 9 of `AGENTS.md` (antivirus): no large inline PowerShell, never copy or rename an executable and run the copy.
- Host benchmarks are allowed only as throwaway code under `build/cpu1/` built with the normal toolchain. Say what they measured. Host timings are only hints; the board is a Cortex-M33 at 160 MHz.

## Goal

The owner wants to know where the demo clearly spends CPU it does not need to. CPU utilization is the main figure the demo shows. Find the places where the firmware does work it does not need, does it more often than needed, or does it in an expensive way, and rank them by expected saving in CPU points on the board.

Known board figures (16 MB demo image, 0.6.0.7, 2026-12-19/20):

| Scenario | CPU busy | Notes |
|---|---:|---|
| Fan screen, nothing playing | ~30% (to be confirmed by the plan below) | `lcd_console` holds most of it; `LV_DEF_REFR_PERIOD 16`, fan scene renders at ~61 fps |
| `v_real` with audio, 30 fps | ~33% | own LZ4 decoder, decode ≈ 9.1 ms/frame |
| `v_real` + verifying an update at 250 KB/s | ~70% | `http` task; the AES driver polls in this image |
| Flash erase | ~100% | IRQs masked by the SDK per 4 KiB sector (chip-limits #8), known and out of scope unless you see a cheaper route |
| LED ring | ~1.3 points total | already measured, low priority |

## What to look at (at least)

1. **Idle fan screen:** why it costs what it costs. LVGL refresh period, full-screen vs partial invalidation, animation rate vs the panel's real refresh, draw buffer size and render mode, SPI/DMA waits that spin instead of blocking, the console/LCD task loop (`lcd_console`), anything polling with a short delay or `taskYIELD` loops.
2. **Video playback:** per-frame copies (PSRAM ↔ DTCM ↔ DMA buffer), byte swaps done on the CPU, LZ4 decode hot loop, band skipping, wait loops on the DMA, audio feeding (I2S ring refills, sample conversion), A/V sync work, ambient edge sampling for the LEDs.
3. **Update receive and verify (SIV2):** AES-CMAC/CTR path, whether the crypto engine is driven by polling, chunk size vs per-call overhead, copies of each chunk, flash program path, HTTP receive buffers and socket reads.
4. **Wi-Fi and HTTP idle cost:** polling loops, timeouts, telemetry the PC panel requests (how often, how big, cost of formatting on the board).
5. **Tasks and timers:** tick rate, tasks that wake periodically with nothing to do, priorities that cause extra switches, stats collection cost.
6. Anything else you find that is clearly wasteful.

Be precise: "clearly" means you can point at the code and say what is wasted. Separate high-confidence findings from guesses. Don't list style issues or memory savings that don't change CPU.

## Deliverable: `docs/cpu-audit.md`

Written for the owner (an embedded engineer). For each finding:

- ID (C1, C2, …), title, scenario it affects (idle / video / update / Wi-Fi / all).
- Where: file and line(s), including SDK files where the cost lives.
- What is wasted and why, with numbers: cycles, µs per frame, calls per second, bytes copied per second. Show the arithmetic. Mark estimates as estimates.
- Expected saving in CPU points on the board (a range), and confidence (high/medium/low).
- Proposed fix in a few lines, its risk (chip limits from rule 7 of `AGENTS.md`, SDK behaviour, A/V timing) and its size (S/M/L).
- How to measure it on the board with the existing tools (`tools/console.py`, `SYS CPU`, `BENCH`, `ASSET PLAY`, `tools/siv_push.py`, `tools/packpush.py`): exact commands and the figure to compare before and after.

Start the document with a ranked summary table (finding, scenario, expected saving, confidence, size) and end with a short "checked, not wasteful" list, so the owner knows what was looked at and ruled out.

## Acceptance criteria

- [ ] `docs/cpu-audit.md` exists with the summary table, the findings and the ruled-out list.
- [ ] No other file in the repo changed (`git status` shows only `docs/cpu-audit.md`, plus ignored files under `build/`).
- [ ] Every finding has a file/line reference and a board measurement plan.
- [ ] `powershell -ExecutionPolicy Bypass -File scripts/check.ps1` still passes (nothing should have changed it).

## Final message format

1. Files written.
2. Top findings (ID, one line each, expected saving, confidence).
3. Host builds or benchmarks you ran, and their results.
4. Exact board commands for Claude to run first, in the order you recommend, with what to expect.
5. Things you could not determine without the board.
