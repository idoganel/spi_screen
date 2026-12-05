# Hardware profile (M1)

How board #2X (CC35x1E, Cortex-M33 at 160 MHz, ST7789 240x240 over 40 MHz SPI)
handles the workload. Measured 2026-11-18 on the M1 image with
`tools/perfrun.py --duration 10` (1 s warm-up, `SYS LOG 1000`, overlays off,
Wi-Fi not joined unless stated). Raw data: `telemetry.csv`, `summary.md` and
`charts.html` from the run (not committed; rerun with the command at the end).

## CPU and frame rate

| Scenario | CPU idle % | LVGL task % | Console/video task % | Audio task % | FPS | Frame p50 / p95 / max ms | Missed (>16 ms) | SPI busy % |
|---|---:|---:|---:|---:|---:|---|---:|---:|
| Idle (demo off) | 99 | 1.7 | 1.0 | – | 0 | – | 0 | 0 |
| Fan UI, sweep demo | 33 | 65.7 | 2.7 | – | 56.7 | 11 / 19 / 27.6 | 238 of 583 | 16 |
| Fan UI, realistic demo | 69 | 30.3 | 1.7 | – | 52.1 | 7 / 8 / 40.1 | 10 of 525 | 4 |
| Full-screen scene, dtcm8s | 60 | 39.8 | 2.2 | – | 38.3 | 26 / 27.4 / 27.4 | all | 89 |
| Full-screen scene, dtcm8c | 56 | 42.1 | 2.1 | – | 35.9 | 27 / 28.6 / 28.6 | all | 84 |
| Full-screen scene, dmem16 | 60 | 45.6 | 2.2 | – | 38.2 | 26 / 27.5 / 27.5 | all | 89 |
| Video + audio, `av_motion` (LZ4, 44.1 kHz PCM) | 64 | 0.2 | 31.8 | 5.6 | 29.7 video | 25 / 26 / 26.0 | 0 late, 0 dropped | 63 |
| Video + audio, `av_sync_cheap` (22 kHz ADPCM) | 95 | 0.2 | 2.7 | 3.9 | 29.7 video | 1 / 24.7 / 24.7 | 0 late, 0 dropped | 4 |

- The `sys_log` task itself costs 0.23–0.27% CPU at one line per second; the
  input task 0.2–0.6%; the Wi-Fi task 0.05% while not joined.
- **Full-screen rendering is SPI-bound**: 89% of wall time the LCD DMA is
  moving pixels (wire limit 23.0 ms per 115 KB frame, F4), the CPU is 60% idle.
  Every full frame exceeds a 16 ms refresh, so "missed" counts all of them;
  ~38 FPS is the ceiling for full-screen redraws at 40 MHz.
- **Partial-update UI is CPU-bound**: the sweep demo (large arc changing every
  frame) uses 66% CPU for 57 FPS; the realistic demo (small changes) 30% for 52
  FPS. Longest gap in the realistic demo (1.0 s) is the demo's own hold.
- **Video**: decode p95 12.6 ms per frame for high-motion LZ4 content
  (`av_motion`), 8.9 ms for the mostly static clip; I2S ring never below 3 of 4.

## Memory

| Region | Size | Static use | Free | Main users |
|---|---:|---:|---:|---|
| DTCM (160 MHz) | 64 KiB | 51,141 B (78%) | 14.4 KB | LVGL draw buffer pair 32,640 B, hot state |
| DMEM (80 MHz) | 509 KiB | 484,565 B (93%) | 36.2 KB | 2nd draw pair 32,640 B, SPI stage/RX 32,768 B, LVGL pool 65,536 B, LVGL stack 12 KB, asset frames 86,400 B, audio ring 4 KB, SYS 9.2 KB |
| PSRAM | 8 MiB | all reserved | – | pack 8,056,768 B, Wi-Fi RTOS heap |

| Live (lifetime minimum / high-water) | Value |
|---|---|
| FreeRTOS heap (PSRAM) free, not joined | 314,136 B |
| FreeRTOS heap minimum during a 4.7 MB Wi-Fi pack upload | 133,104 B |
| LVGL pool high-water / total | 8,972 / 63,660 B (fragmentation 1–4%) |
| Stack free min: lvgl / console / audio / input / sys_log | 8,592/12,284 · 1,528/4,092 · 2,680/3,068 · 1,896/2,044 · 2,680/4,092 B |
| Stack free min: IDLE / timer / wifi | 396/512 · 412/512 · 6,568/8,188 B |

DMEM is the tight region: 36 KB free in the Wi-Fi build. The 16 KiB timeline
trace option (`LV_TRACE=1`) fits only in a profiling build.

## Wi-Fi upload scenario

Joined, then `tools/packpush.py` uploads repeated during the fan UI. One full
4.7 MB pack arrived (`http_bytes=4,699,788`); the heap minimum dropped to
133 KB. By design the pack-ownership protocol **pauses LVGL while a pack is
replaced** (FPS ≈ 0 during the upload), so this scenario measures the upload,
not UI-plus-traffic. A UI-under-network-load scenario needs a traffic source
that does not replace the pack.

**Open issue (2026-11-19):** after the runner's wifi-upload scenario the console
stopped answering once (`spi_pct=99`, `spi_errors=1`, FPS ≈ 0, `SYS LOG off`
not processed). A manual repro with the debug probe attached did not fail: one
upload, then three back-to-back uploads with `SYS LOG 1000` on, all at about
690 KB/s, with LVGL running afterwards. Root cause unknown; candidates are the
F4 polled command path, the M1 SPI hooks, the runner's concurrency, or the
unbounded `st7789_wait` semaphore. Tracked as a ROADMAP follow-up.

## Measurement definitions and costs

`SYS RESET` starts an independent scenario window. Existing `LV STATS`, scene,
mode and bench resets do not clear it. SYS lines are cumulative snapshots since
RESET; use the final snapshot, not averages of cumulative FPS/percentiles.
Allocator and stack high-water values retain their lifetime meanings.

| Metric | Method | Cost and limits |
| --- | --- | --- |
| Task CPU | FreeRTOS run-time stats, 64-bit task counters; subtract RESET baselines matched by handle and task number; divide by elapsed counter ticks | One cheap read per switch. RESET/CPU/MEM enumerate tasks only on request. ISR/scheduler time is charged to the scheduled task. No allocation. |
| Clock/wrap | SDK `TimestampP_getNative32`, RTC TIME8U, 125 kHz; unsigned 32-bit deltas extended under a short IRQ mask | 8 us resolution, 125 times scheduler tick rate. Read within 9.54 hours: switches and the 50 ms SYS service do this. Interrupt-safe, unlike the existing task-only SysTick profiler clock which retries pending ticks. DWT availability varies. Frame/decode durations retain the existing cycle profiler. |
| Idle/other | Existing idle-task identity and scheduled ticks; high-resolution IDLE task row also printed | Legacy idle has 1 ms resolution and includes ISRs while idle is scheduled. `other_pct=unavailable`: no independent ISR accounting. `unaccounted_us` includes the current uncommitted slice, deleted tasks and snapshot skew; it is not ISR time. |
| Static RAM | Same linker extents as MEM for DTCM/DMEM; exported sum of PSRAM scratch/header/pack/heap section sizes | Request-only formatting. Contiguous extents include alignment holes. `memmap.py` remains the subsystem audit; no duplicated map parser. |
| Live RAM | FreeRTOS heap free/minimum; `lv_mem_monitor` total/used/high/fragmentation cached by the LVGL owner approximately once a second | No LVGL calls in console/logger. Cache age printed; synchronous LV BENCH/PROF can make it older. Pool and heap minima are lifetime values. |
| Stacks | RTOS high-water scans converted from words to bytes; kernel creation hook records exact allocated span including alignment | RESET/CPU/MEM only, never periodic LOG. `stack_free_min=minimum_free/allocated_bytes`. Fixed 32-entry snapshots/stack registry; failures/overflow are explicit. |
| LV frame | Existing frame bracket: scene update, timer/render, flush waits and final DMA drain; count only calls producing render events | One extra histogram update per rendered refresh. FPS is rendered refreshes; stationary scenes correctly report zero. No output/allocation. |
| Missed refresh | Count each rendered refresh once if its work exceeds the configured 16 ms period | Not the number of elapsed 16 ms slots and not panel VSync. Full-frame SPI transfers necessarily exceed 16 ms. Idle with no invalidation is not missed work. |
| Longest gap | Difference between completed rendered refresh timestamps | Includes holds and upload pauses between actual refreshes. Zero until two completions. Modulo microsecond timestamps require gaps below 71.6 minutes. |
| Percentiles | Three fixed 128-bin histograms, 1 ms bins; nearest-rank p50/p95/p99 plus exact max | 1560 B total, included in SYS DMEM. Quantiles use bin upper bounds, capped at maximum; error below 1 ms except the >=127 ms overflow bin, which conservatively returns the exact maximum. |
| VIDEO frame/decode | Bracket `asset_playback_frame` through drain; use existing summed decode cycles | Excludes intentional hold. Late means processing finished after its absolute rational end-of-frame deadline. VIDEO does not drop dependency frames. |
| A/V frame/decode | After audio-master frame selection through final DMA drain; sum band decode cycles | Excludes waiting for the audio deadline. Late means presentation at/after the next frame's sample deadline. If more than one period behind, scheduler skips to latest due frame; skipped frames are dropped. |
| SPI | Submission start to completion callback RTC ticks; accumulate wall time and successful complete bytes, including partial in-flight time in snapshots | Two timing hooks per job. Includes SDK submit/callback latency; excludes polled FIFO commands. Bytes are credited whole on completion, even across RESET. Driver errors counted once. Compare LCD RAW for physical wire efficiency. |
| I2S | Existing underrun sites and queue minima update SYS directly, including short clips/restarts | One fixed update per completion/error. Minimum ring is queued transactions out of four; `i2s_running` is a current state. RESET clears SYS window counters, not existing audio stats. |
| HTTP RX | Successful socket receive lengths, headers plus body | One integer addition per receive chunk. Zero offline. This is application HTTP traffic, not total radio RX. |
| Logging | Static priority-zero task, 4096 B DMEM stack; identical formatter for STATS and LOG, periods 250..60000 ms | Formatting/UART output only in the task. Shared UART mutex in both variants. Higher-priority work can delay logging. Stack scans never occur in periodic logging. |

Check `registry_overflow=0`, nonzero stack sizes, and CPU totals close to 100%
over a multi-second window. The fixed stack registry flags excess task churn;
it never silently grows. Preserve all per-task rows, including IDLE, audio,
console/video, LVGL, sys_log and the SDK network tasks.

Rendering storage is **32,640 B DTCM draw pair + 32,640 B DMEM draw pair**,
shared with LCD/video, plus **32,768 B DMEM SPI TX/RX staging**. LVGL uses one
pair at a time, but both stay reserved. Pool/stack are 65,536/12,288 B DMEM.
Decoded ANIM/still buffers total 86,400 B DMEM; the audio ring is 4096 B DMEM
(its stack/control state is additional). Pack/header are PSRAM: 64 B header,
8,056,768 B pack with Wi-Fi or 8,384,448 B offline. Do not add these reservations
again to the map totals or confuse them with pool/heap live allocations.

## Profiler evaluation and overhead

The evaluated source is LVGL 9.6 `src/debugging/profiler/lv_profiler_builtin.c`
and its public header. Its hooks and `draw_prof_hooks.h` define the same four
LV_PROFILER macros. Its ARM item is 16 B (64-bit tick, char, aligned pointer),
allocated from the LVGL pool with a context. A 16 KiB buffer holds 1024 items.
When full, `lv_profiler_builtin_write` calls `flush_no_lock`, which formats
every event with `lv_snprintf`. It is a synchronous flush buffer, not a retained
ring. A console callback would print during rendering; even discarding text
pays that formatting cost and loses the timeline. **Built-in remains disabled**;
no invented measured CPU percentage is assigned to this rejected backend.

Normal builds compile drawing/timeline hooks out. `LV_PROF=1` keeps the existing
custom inclusive/self drawing profiler. `LV_PROF=1 LV_TRACE=1` selects the
boundary timeline instead: refresh, render, flush, wait and asynchronous DMA.
It reserves **2048 x 8 = 16,384 B DMEM**, plus control state. Drawing hooks and
their accumulator are omitted in this variant to preserve the Wi-Fi DMEM
margin; `LV PROF` explicitly directs the owner to SYS TRACE. Normal/drawing
profile output fields retain their existing names and order.

`SYS TRACE on` arms three seconds, stopped by the SYS task (up to a service
interval late); `off` stops early. Overflow replaces oldest records, so a busy
capture retains less than three seconds. `dump` stops recording before printing
and reports written/retained counts. Use actual first/last timestamps. The host
converter discards incomplete edge scopes and puts refresh, nested LVGL work,
and DMA on separate lanes. Optional trace record/IRQ-mask cost is separate
from normal stats, and needs a board measurement.

One million Win32 Debug histogram+counter samples measured **0.005 us/sample**,
equivalent to **0.000031% CPU at 62.5 samples/s**. This covers common arithmetic
only, excluding target clock reads, scheduler hooks, bus/audio updates, pool
scans and formatting. No fresh simulator comparison is available because host
cleanup was denied. After a successful host build, run three times each and
compare median `workload_us/frame`:

```powershell
build/host/Debug/spi_sim.exe --bench 4000 --scene fan --format rgb565s --demo sweep --metrics 0 --mem 0
build/host/Debug/spi_sim.exe --bench 4000 --scene fan --format rgb565s --demo sweep --metrics 1 --mem 0
build/host/Debug/spi_sim.exe --bench 4000 --scene fan --format rgb565s --demo sweep --metrics 1 --mem 1
```

Memory overlay is hidden by default in all simulator/firmware displays. LVGL
still runs its stock 300 ms memory timer while hidden; SYS's cached pool scan
runs once a second. Include both costs in normal measurements. An engineering
budget of 200 cycles per clock read at 1000 switches/s, 200 cycles per bus/audio
hook at 1000 hooks/s, and 1000 cycles per LV frame at 62.5 FPS is about **0.29%
of 160 MHz**, before occasional scans/formatting. Expected normal fan overhead
is below 1%; this estimate is **not board verification**.

Compare matched uninstrumented F4 and M1 normal fan captures with overlays off;
then M1 LOG off vs LOG 1000. Record idle/task CPU, FPS, render time, SYS task CPU
and pool high-water. Repeat `LV MEM 0` versus `LV MEM 1` to measure overlay render
cost separately. Board #2X 2026-11-19: the `sys_log` task itself uses
**0.23–0.27% CPU** at `SYS LOG 1000`; F4 → M1 full-scene FPS stayed within
noise (39.3 → 38.3 dtcm8s). Not yet measured: `LV MEM 1` overlay render cost
and trace build CPU cost.

## Offline validation and budgets

Standalone `scripts/test-fw-host.ps1`: **8/8 PASS**, MSVC Win32 `/W4 /WX`.
Coverage includes histogram edges/overflow/quantiles, repeated counter wraps,
formatter truncation/max values, recorded/fake serial parsing, scenario matrix,
echoes, upload-failure cleanup, reports and trace wrap, plus existing transport,
LV parser, idle, real audio service and A/V watchdog tests. Python tests open no
COM port, socket, subprocess join or credential file. `git diff --check` passes.
An isolated TI linker fixture also validates the new PSRAM RUN_SIZE symbols:
4096-byte scratch + 64-byte header + 128-byte test payload exports 4288 bytes.
This checks linker syntax/arithmetic only; it is not an application placement audit.

| Required check | Result (reviewer rerun, outside the Codex sandbox) |
| --- | --- |
| `scripts/check.ps1` | PASS (after the reviewer's `sim_main.c` fix: the `SYS HOST` line prints only with `--metrics`/`--memory`) |
| `scripts/build-fw.ps1` | PASS, 0 warnings in our files, signed image **1,707,596 B**, audits pass |
| `CC35_WIFI=0` and `LV_PROF=1 LV_TRACE=1` variants | not rerun by the reviewer |

The Codex sandbox could not read the ignored pack inputs, so its own firmware
builds stopped at the pack `.incbin`; the table above is the reviewer's rerun.

Saved pre-M1 `build/m1/before-wifi1.map` parses with memmap. Its signed image
was **1,701,832 B**, DTCM **50,721 B**, DRAM **475,301 B**, CRAM **14,072 B**,
PSRAM reserved **8,388,608 B**. This is a saved starting artifact, not a fresh
baseline rebuild. Generated memory-map.md tables are older.

| Evidence | Before | M1 delta/result |
| --- | ---: | --- |
| Final signed image / RAM regions | Saved baseline above | signed 1,707,596 B (+5,764); DTCM 51,141 B; DMEM 484,565 / 520,752 B; audits pass |
| SYS DMEM input, normal | 0 | 9224 B `.internalRAM.bss.sys`, including stack/TCB/tables/histograms/text |
| SYS ordinary bss/data input, normal | 0 | 296 B, expected DTCM, excluding linker padding |
| RTC extension state | 0 | +16 B ordinary bss, expected DTCM |
| Timeline ring | 0 | +16,384 B DMEM plus small control state; trace only |
| Existing DMA/pool/asset reservations | Existing sizes | unchanged sizes and regions |

Object counts are not linked region deltas. Widened kernel counters, alignment,
queues/mutexes and TCB changes also cost memory. Final image margin (>=64 KiB)
and Wi-Fi DMEM margin (>=16 KiB) still need the audit. After successful linking,
preserve each variant map and regenerate/compare with the existing tools:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/memmap.ps1 -Variant m1-wifi1 -Document
python -B tools/memmap.py --map build/m1/before-wifi1.map --variant before --map build/fw/spi_screen.map --variant m1
```

## Exact reviewer steps

After successful clean builds/audits and review/flashing by the owner, open
COM17, 115200 8N1, no flow control. Leave physical controls untouched:

```text
LV PERF 0
LV MEM 0
LV SCENE fan
LV MODE dtcm8s
LV DEMO sweep
SYS RESET
SYS LOG 1000
```

Wait ten seconds, then:

```text
SYS LOG off
SYS CPU
SYS MEM
SYS STATS
LV MEM 1
LV MEM 0
```

Expect `SYS RESET OK`, `SYS LOG OK`, then a complete `SYS t=<ms> cpu_idle=<0..100>
fps=<n.nnn> p95_ms=<n.nnn> spi_pct=<n> heap_min=<B> ...` once a second. Off stops
the stream. CPU prints `task=<name> id=<n> pct=<n.nn> runtime_us=<n>` for every
task, followed by idle %, unavailable-other, residual and registry overflow.
MEM prints static regions, live heap/pool/fragmentation/cache age, named buffers
and each task's `stack_free_min=<B>/<size>`, ending `SYS MEM END`. Require positive
heap/pool free, useful stack margins, nonzero stack sizes and overflow=0.
STATS does not reset counts. LV MEM shows/hides the memory overlay.

D9 appends `over33`, `periods`, `idle_ticks` and `over50` to the existing
SYS line, in that order. `ASSET PLAY` report lines also include
`over33= periods= over50=`.

- `periods` counts completion gaps between successive LVGL frames or video
  frames. Deliberate display handoffs and the first completed frame of a
  segment have no measured period.
- `over50` is the **dropped-frame count**: periods strictly above
  50,000 µs. That is 1.5 frame periods at 30 fps, so the previous frame
  stayed on screen for two slots. The benchmark grades this one (owner
  decision, 2026-11-27).
- `over33` counts periods strictly above 33,333 µs. It is kept for
  information only and is not a drop count. A video paced at exactly 30 fps
  has periods that jitter around 33,333 µs, so about half land just above it
  with no visible drop. First D9 board matrix: B2 had 0 late frames and
  30.0 fps but counted about 70 of 149 periods per play over 33,333 µs.
- Existing `missed` keeps counting LVGL refresh work above 16 ms.
- The benchmark uses differences of cumulative one-millisecond idle ticks to
  estimate peak load in one-second intervals.
- `vgap_max_us` is the longest video period completed since the previous
  periodic `SYS LOG` sample, or zero if none. On-demand `SYS STATS` leaves it
  pending for the next periodic sample.
- `video_age_ms` measures from the last video completion while playing, or
  from play start before the first frame. It reads zero outside playback.
- `erase_ms` accumulates time in completed OTA slot preparation and cleanup
  brackets since `SYS RESET`, including builds that keep audio running.
- `held_ms` at the end of the play result sums full video periods strictly
  above 100 ms, then converts that sum to milliseconds.

D9b runs `sys_log` at priority 4 in both scheduler variants, above audio
and media. The task waits on its queue up to the 100 ms fan deadline
with the existing 50 ms service cap. Each tach sample sorts up to 16
intervals and updates counters. A 1,000-cycle budget per sample is
0.00625% of a 160 MHz core. At 4,900 RPM the tach adds about 160 edge
interrupts per second. The 1 Hz SYS line runs the existing histogram
scans, formats one line and sends it through the blocking UART. UART
wire time is about 45 ms for a 520-byte line at 115,200 baud. Scheduler
CPU excludes the time the task is blocked on UART and includes formatting
and runtime charged to the task while it is scheduled. The earlier M1
priority-0 board result was 0.23–0.27% at one line per second, in a
different workload. The matched D9/D9b measurement is in the board procedure.

### D9b media and OTA timeline

Product firmware reports the timeline capability as `trace=0|1` in `BENCH INFO`.
`CC35_BENCH_TRACE` defaults to 0 for the default product and 1 for the
SIV product. With `trace=0`, the console replies `TRACE ERROR disabled`
and benchmark runners skip trace capture. Both builds report the per-play
gap statistics on `ASSET PLAY`.

`TRACE RESET` clears the logical history, `TRACE ON` starts or resumes
recording, `TRACE OFF` freezes it, and `TRACE DUMP` freezes and prints it.
Tracing starts off at boot. The independent LVGL profiler's `SYS TRACE`
commands use their own buffer. `SYS MEM` reports the combined reservation
as `trace_PSRAM`. It covers 1,088 B for the play histogram and, with the
timeline enabled, an additional 524,288 B for 65,536 × 8-byte records.
The CPU owns this region and the linker keeps it out of boot
initialization. Lite omits the product benchmark commands and reservation.

An in-memory record holds the low 32 bits of RTC `TIME1U` microseconds, an 8-bit
type and a 24-bit value. Both video players compute periods from these same
completion stamps. A SKIP-only frame uses its RTC start plus the preceding
pixel frame's latency, excluding latencies over 100 ms so that an erase
inside a frame is counted once. Catch-up playback keeps stamps in frame order.
Unsigned subtraction handles RTC wrap at
about 71.6 minutes. Work, decode and SPI wait still use the cycle profiler,
which can under-read with the SysTick fallback when an erase masks interrupts.

One frame record carries gap µs and marks lateness in its type. One fully
assembled chunk record represents both
receive and verify start, with the chunk size as its value. Verify end
records elapsed µs. Other values are HTTP receive bytes, audio
underruns or the LCD timeout count. `erase_start` (type 7) carries zero and
`erase_end` (type 8) carries elapsed milliseconds for one OTA slot bracket.
Trace values saturate at `0xFFFFFF`. For a frame period this means at least
16.777215 s. The decoder recovers the period from consecutive frame stamps
when both are retained and sets `capped=1` in the CSV. The play summary and
stream use the full period.
The first video frame of a timing segment has gap zero. The trace capacity
covers 60 s at 30 fps with an average budget of about 1,060 additional
records per second. A faster stream of events overwrites older records.

The dump opens with `TRACE BEGIN us=… written=… retained=… order=stamp`.
Each `TRACE DATA` line carries a zero-based record index, CRC32 and
base64. Each record uses two unsigned varints. The first contains the
modulo-32-bit RTC delta. With `order=stamp`, the decoder interprets it as
signed because a predicted SKIP stamp can be ahead of the next recorded
event, then stably sorts by the unwrapped stamps. Adjacent records must be
less than half an RTC wrap apart. The second varint stores the type in
bits 0–2 and 27 and the value in bits 3–26. Up to 16 records share a line.
`TRACE END` closes the dump. At 115,200 baud with 8N1 the wire carries
11,520 bytes/s. Estimated wire time for 60 s of 30 fps video alone is
1.5 s. With 250 KB/s OTA, three reads per chunk and typical varint sizes,
budget about 11–15 s for a 60 s dump. A full ring with maximum-size
varints takes up to about 79 s. USB/UART buffering and scheduling can
add overhead.

Cycle estimates from the TI Clang Cortex-M33 disassembly and a budget
for memory latency are below. Measure actual latency on #2X.

| Path | Added work and estimated cycle budget |
| --- | --- |
| Video frame | Existing gap conversion feeds the histogram. A bin increment, min/max, thresholds, one 32 × 32 multiply and 64-bit sums take about 50 instructions plus call/return. Budget 100–300 cycles per frame with PSRAM access. The trace-off branch adds about 10 cycles. |
| Enabled trace record | Shared IRQ-masked append adds one RTC read, an index increment, packing and one `STRD` to PSRAM. Budget 50–200 more cycles including peripheral and cache latency. Video adds one record even when late. At 500 cycles/frame and 30 fps the combined budget is 0.0094% CPU. |
| HTTP read and audio callback | The existing IRQ section covers trace append. A read adds one trace call and the same 50–200-cycle append when enabled. Audio adds a branch on fill updates and appends only on underrun. |
| Verify chunk and LCD timeout | Verify has two observer checks/calls around the timed operation. Each append adds an IRQ save/restore around the shared append. Budget 75–250 cycles per event enabled and about 30–60 per event disabled. LCD uses the same wrapper on timeout. |

Histogram reset and playback timestamp reads happen at play boundaries.
Percentile scans, integer SD, CRC32, base64 and UART output run at the play
summary or dump. The board handoff records `SYS CPU task=sys_log`, fan
sample count and SYS cadence to check priority and instrumentation costs.

Generate local fixtures, close the serial terminal, then run the full matrix:

```powershell
python -B tools/assetpack.py testpack build/assets-test.bin
python -B tools/assetpack.py testpack build/av.bin --av
python -B tools/perfrun.py --port COM17 --duration 10 --warmup 1 --period 1000 --assets-pack build/assets-test.bin --av-pack build/av.bin --out build/m1/board --scenarios idle sweep realistic full-dtcm8s full-dtcm8c full-dmem16 assets av_motion av_sync_cheap wifi-upload --upload-pack build/assets-test.bin --join-credentials secrets/wifi.json
```

Only the reviewer executes board commands. Optional join delegates credentials
to existing wifi.py before opening the capture port; subprocess output is
discarded and failures are generic. The runner does not read/print credentials.
Omit the join option if already joined. Omit wifi-upload and its upload/join
options for an offline matrix. Pack changes use existing packload into volatile
PSRAM outside measurement, with baud restored to 115200; no flashes or resets.
Without explicit `--port` and `--out`, parsing exits before serial import/I/O.

Outputs: `telemetry.csv`, Markdown summary including per-task CPU/live memory,
and self-contained `charts.html` with scenario/metric selectors and no network
libraries. Playback rounds duration up to whole clips (maximum 1000 loops).
Failures attempt to stop logging and preserve captured partial data; missing clips
and board errors fail the run. SYS fields accept additions without changing
existing field names. HTTP uploads repeat during the window and finish the
last bounded request before final capture.

For the trace image, send `SYS TRACE on`, wait at least 3.1 seconds, then
`SYS TRACE dump`. Save that section as `build/m1/trace.txt` and convert:

```powershell
python -B tools/tracejson.py build/m1/trace.txt build/m1/trace.json
```

Expect `TRACE BEGIN ticks_hz=125000 written=<n> retained=<min(n,2048)>`, bounded
records and `TRACE END`. Open JSON in an existing Chrome/Perfetto viewer.
Only board review can establish physical SPI/DAC correctness, scanout latency,
radio contention and the remaining <1% CPU acceptance criterion.

## VP1 video memory and SPI measurement

With `CC35_VIDEO_PROFILE=1`, `MEM BENCH` measures 16,320-byte sequential
CPU reads and writes in DTCM, DMEM and PSRAM, then decodes one real
compressed band in each source/destination pair with SPI idle and with
one band in flight. Cold samples publish dirty cache lines and invalidate
under an interrupt mask. Warm samples prime the tested data before
timing. Write rates describe CPU-visible stores and their barrier,
with cache writeback outside the timed interval. The diagnostic reuses
the display bands while LVGL is paused and needs 16,320 aligned spare
bytes beyond the end of the mapped pack.

`host16dmem` reuses both existing 16,320-byte DMEM display bands while
the player owns them. The 80 MHz DMEM write cost and the RGB565
`REV16` pass trade against halving host DMA beats. The fixed SPI clock
still sets wire time. The PSRAM-to-DMEM prefetch build uses two 8 KiB
DMEM slots so the CPU and NS uDMA can work on different bands. With
the SDK SPI path's extra RX buffer it uses two 4 KiB slots. The CPU
control uses one 16,320-byte slot, or 8 KiB with SDK SPI.
SWRU626 §8.6.4 documents a single active uDMA job shared by the two
banks. §8.10.15–18 specifies aligned NS source and destination
addresses, a 32-bit word count, and `NSMODE=0, JDIR=0` for the
external-to-internal memory copy. SDK 10.20.00.39
`driverlib/xip.c:XIPStartUDMATransaction` selects the same UDNS bank.
See [chip limits](chip-limits.md#13-spi-tx-dma-request-lacks-a-documented-four-slot-guarantee-vp1)
and the [VP1 board handoff](tasks/VP1-board-handoff.md) for the HDR32 probe.
