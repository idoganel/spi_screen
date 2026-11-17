# Task F2b: profile the fan scene's render cost and cut it

**Starting point:** latest commit. You run in a git worktree. Read `AGENTS.md`, `docs/PLAN.md`, `docs/benchmarks.md` (board numbers: the fan scene costs **~12.3 ms of CPU per frame for only ~14 KB of changed pixels**, ~140 cycles/pixel, at 54 FPS; `-O2` didn't help, CRAM placement gave 7%), `docs/firmware.md`, `config/lv_conf.h`, `ui/`, `sim/sim_main.c`, `platform/cc35xx/lvport.c`. LVGL reference (read-only): `third_party/lvgl/src/misc/lv_profiler.h`, `src/misc/lv_profiler_builtin*.{c,h}`, `lv_conf_template.h` (profiler section), `src/draw/sw/` (arc, label, fill, mask, blend), `src/widgets/arc/lv_arc.c` (invalidation). **No git writes, no hardware, no network, never open `secrets/`.** `third_party/lvgl/` stays unchanged.

## Goal

Find out which drawing work makes the fan scene cost ~12 ms per frame, and reduce it while the screen keeps the same look (same elements, layout and colours; small rendering differences are fine). The fan is the product UI; CPU left over matters because the same chip will later run the fan's control logic. You can't run on the board, so build a profiler that works identically on host and target, use the host to rank costs and test changes, and give the reviewer the board commands to confirm.

## Deliverables

### 1. Draw profiler (host + target, same code)
- Use LVGL's profiler hooks from `lv_conf.h` (`LV_USE_PROFILER` with custom `LV_PROFILER_BEGIN_TAG` / `LV_PROFILER_END_TAG` (or whatever 9.6 actually uses; check the source) and the per-module switches such as draw/refr/label), mapped to a small, allocation-free accumulator of our own: per tag, call count and total cycles (target: the cycle counter `prof.c` uses; host: QueryPerformanceCounter, in `sim/`). Fixed-size table, tags keyed by pointer, overflow counted. When disabled (default for normal builds?) it must cost nothing; decide whether it's always compiled in (if overhead is negligible, measure it) or a build switch (`LV_PROF=1` make variable / CMake option). Document the choice.
- The accumulator itself lives in a shared, platform-independent module (e.g. `ui/` is LVGL-only, so put it in a new `common/` dir compiled by both builds, with the timer as a callback) and has a host unit test.
- Target console `LV PROF [seconds]`: reset, run, print the top 15 tags by cycles per frame (µs/frame, calls/frame, % of render). Simulator `--prof <frames> --scene fan` prints the same table.

### 2. Realistic workload
- The demo currently changes speed, temperature and mode every frame, which a real fan UI doesn't. Add a demo profile `realistic` to `ui_demo`: the fan icon spins continuously at the current speed, values change at most every 1 s (with the same deterministic `now_ms` rule). Keep the existing one as `sweep`. Target `LV DEMO sweep|realistic`, simulator `--demo sweep|realistic`. Default stays `sweep` for tests; the board bench reports both.
- `LV BENCH` / `LV STATS` already report task busy %; make sure there's also an **idle %** figure for the whole system (FreeRTOS idle-task based) so "CPU left for fan control" is a direct number.

### 3. Cut the cost
Using the host profile (the ranking of draw tasks should roughly carry over to the M33), try changes one at a time and **keep only those that measurably help**. Record each attempt (kept or rejected) with before/after host numbers in `docs/benchmarks.md` under a new "F2b host experiments" section. Candidates to evaluate, not a fixed list:
- How much area each animated element invalidates per frame (arc value changes, the 48 px number, the fan icon) and whether overlapping invalidations force the arc's anti-aliased mask to be recomputed for areas that only contain the label.
- The fan icon's drawing method (vector primitives every frame vs a pre-rendered image rotated by LVGL vs a small set of pre-rendered frames).
- Arc settings (rounded ends, width, background arc redraw), font bpp/size, opaque backgrounds behind changing text so less is blended.
- LVGL config: `LV_DRAW_SW_COMPLEX` features actually used, `LV_DRAW_SW_SHADOW_CACHE_SIZE`, circle cache, layer buffer size, `LV_USE_DRAW_SW_ASM` options available for Cortex-M33 without Helium (check which exist in 9.6).
- Draw buffer band height (34 rows now) only if the data says it matters.

### 4. Look and tests
- Before/after headless dumps of the fan scene at a few times, saved under `build/` (not committed) and listed in the final message, so the reviewer can compare looks.
- `scripts/check.ps1` passes; update tests only where behaviour intentionally changed (new options), keep determinism/format-equivalence tests.
- Firmware builds with 0 warnings in our files; `scripts/build-fw.ps1 -Clean` and the F2 audit pass.

### 5. Docs
- `docs/benchmarks.md`: host profile tables (before/after), the experiments log, and a "board commands to confirm" block.
- `docs/firmware.md`: `LV PROF`, `LV DEMO`, idle %.
- `docs/ROADMAP.md`: F2b → "built, host-measured; awaiting board confirmation".

## Acceptance criteria

- [ ] `scripts/check.ps1 -Clean` passes; `scripts/build-fw.ps1 -Clean` builds a signed image with 0 warnings in our files.
- [ ] Host fan-scene (`sweep`) render time per frame reduced, with the profile showing why; fan scene looks the same in the dumps.
- [ ] Profiler disabled-cost documented (measured on host).
- [ ] `third_party/lvgl/` unchanged; `ui/` stays LVGL-only.

## Final message format

1. Files changed.
2. Design: profiler hooks used and their overhead, realistic demo, each kept optimisation and why it works.
3. Numbers: host profile top tags before/after, host render µs/frame before/after for sweep and realistic, image size, RAM changes.
4. How it's tested; paths of before/after dump images.
5. Exact board commands for the reviewer (flash, `LV PROF`, `LV DEMO realistic`, `LV BENCH`) and what to compare against `docs/benchmarks.md`.
6. Risks and ideas not tried.
