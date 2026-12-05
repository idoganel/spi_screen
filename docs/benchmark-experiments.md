# CC35xx benchmark experiments

This is the log of chip experiments on board #2X: what we changed, what we
measured, and the rates we got. The scenario definitions and pass criteria
are in [benchmark results](benchmark-results.md). The runner is
`tools/benchrun.py`.

## Ground rules (owner, 2026-11-27)

- **Priority for the demo client:** smooth video and UI first. OTA speed
  comes second, so a slower OTA that never disturbs video or audio is the
  better result.
- **Flash budget:** the CC35xx executes at most 8 MB of code from flash. On
  a 16 MB part, the other 8 MB is data (assets). The demo image will never
  approach 11 MB, so 16 MB is plenty. The 11 and 12 MB rows in the OTA size
  extrapolation are arithmetic projections only. On this chip they can't be
  a single code image.
- **Head-to-head:** change one thing per build, run the same scenarios, and
  keep every build's raw data under `build/bench/<experiment>/`.

## V1. OTA verify rates and the rate cap (baseline, 2026-11-27)

Build: `CC35_SIV_OTA=1` product, HSM polling, every task at priority 1
except audio at 2. Tira at RSSI -24 dBm. The container is the full signed
product, 1,746,196 B plaintext in 426 chunks of 4 KiB (1,753,092 B on the
wire). Each row is 3 runs × 4–10 back-to-back verifies over a 30 s window.
Raw data: `build/bench/d9-matrix-run1/`. The rerun with fixed fan and
dropped-frame metrics reproduced every rate within 2%: `build/bench/d9-matrix/`.

| Scenario | Load | Cap KB/s | Verify KB/s | Time per verify | HSM crypto per verify | Slowest chunk | Peak CPU | Avg idle |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| B3 | Verify only, LVGL paused, fan 0% | 250 | 248–249 | 7.01–7.02 s | 1.83–1.96 s | 25 ms | 39–43% | 63–64% |
| B3 | same | none | 559–590 (typ. 586) | 2.96–3.12 s | 2.39–2.52 s | 31 ms | 98% | 9% |
| T1 | Fan screen, fan 60%, 5 s clip every 5 s, verify | 250 | 246–248 | 7.03–7.07 s | 2.75–2.95 s | 39 ms | 79% | 28% |
| T1 | same | none | 398–407 | 4.28–4.38 s | 3.38–3.55 s | 43 ms | 97–99% | 5% |
| T2 | T1 plus `AUDIO TONE` | 250 | 243–245 | 7.12–7.18 s | 3.15–3.39 s | 35 ms | 87–88% | 17–19% |
| T2 | same | none | 353–360 | 4.84–4.94 s | 3.71–3.95 s | 40 ms | 98–99% | 9% |

Video and audio during those verifies (rerun, dropped frame = period over
50 ms):

| Scenario | Cap | Dropped frames per run (of about 900) | Audio underruns | Fan deviation |
|---|---:|---:|---:|---:|
| B2 (video, no OTA) | — | 0 | — | — |
| T1 | 250 | 78–94 | — | 1.8–1.9% |
| T1 | none | 17–25 | — | 1.6% |
| T2 | 250 | 59–62 | 0 | 1.6–2.0% |
| T2 | none | 99–110 | 1–2 | 1.7–3.9% |

- **The 250 KB/s cap holds** to within 1% (243–249 KB/s) under every load.
  That is 2 Mbit/s, twice the 1 Mbit/s requirement. At the cap, the full
  1.75 MB image verifies in about 7.0 s.
- **Uncapped, verify runs at 586 KB/s with nothing else running**, 1.8×
  O1a's 321 KB/s (measured with the LVGL fan screen running). Under video
  it drops to about 400 KB/s, and to about 355 KB/s with audio as well.
- **The HSM is not the limit.** Crypto is about 4.4–5.8 ms per 4 KiB chunk
  alone, and 6.5–9.3 ms per chunk under video and audio load.
- **CPU:** uncapped verify uses the whole CPU. At the cap, peak load is
  39–43% alone, 79% with video and 87–88% with video and audio.
- **0 failed or interrupted transfers and 0 stalls** over both matrices.
- **The video drops frames under any verify.** In T1 the decode average
  rises from 10.5 to 18–19 ms per frame. That leads to V2 and V3.
- Install (flash write) is unchanged from O1b2 on the lite image: erase
  9.77 s per slot, 270 KB/s data uncapped
  ([board-day1-results](board-day1-results.md)).

### What verify does per 4 KiB chunk, and who moves the bytes

| Step | Work | Done by |
|---|---|---|
| 1 | Wi-Fi receive into lwIP, then `recv` into the verify buffer (DMEM) | CPU (CPU-bounce HIF, chip-limits #8, plus the lwIP copy) |
| 2 | Rate cap: token bucket, sleep when over | — |
| 3 | AES-CTR decrypt in place: the HSM reads the buffer and writes the bounce output in DMEM | HSM, using its own bus-master DMA. Not the system uDMA, not the CPU |
| 4 | Copy 4 KiB of plaintext back from the bounce buffer, then wipe the bounce buffer | CPU (`memcpy` plus wipe in `siv_hsm.c`) |
| 5 | S2V (AES-CMAC) over the header, the chunk index and the plaintext, read in place from DMEM | HSM, own DMA. No copy, because the buffer is DMEM and 4-byte aligned |
| 6 | Compare the tag, wipe the plaintext | CPU |

Inputs outside DMEM (PSRAM, flash) or unaligned would also be copied in by
the CPU (`siv_hsm_internal`). The verify buffer is in DMEM, so they aren't.
The CPU copies in steps 1 and 4 are a few 4 KiB copies per chunk. The CPU
cost of the HSM steps comes from *waiting*, as described below.

## V2. HSM blocking instead of polling (`CC35_HSM_BLOCKING=1`)

**Why it should help.** With *polling*, the verify task stays on the CPU
and loops on the HSM status register until the operation finishes. The
CPU is fully busy doing nothing useful, and the scheduler counts it as
load. With *blocking*, the task calls the driver and is put to sleep on a
semaphore. The scheduler runs other tasks (video decode, LVGL) on the CPU
while the HSM works. When the HSM finishes, its interrupt
(`HSMXXF3_hwiFxn`) posts the semaphore and the verify task continues.
"Blocking" means the *calling task* blocks, not the CPU. The CPU is freed
for the rest of the system. The SDK supports it (`HSMXXF3.c:1801`,
`SemaphoreP_pend`).

**Expected:** lower CPU load per verify, and video decode closer to its
10.5 ms. Verify may be slightly slower because of interrupt and wake-up
latency.

**Change:** `firmware/siv_demo/siv_hsm.c` opens AESCTR and AESCMAC with
`RETURN_BEHAVIOR_BLOCKING` when the flag is set.

Results: [head-to-head](#head-to-head-results-board-2x-2026-11-27).

## V3. Video and UI above OTA (`CC35_MEDIA_PRIO=1`)

**Why it should help.** In the baseline, the video player (console task),
LVGL, the stream producer, the HTTP worker that runs the verify, and Wi-Fi
all run at priority 1. FreeRTOS time-slices equal priorities at the 1 ms
tick, so a busy verify takes about half the CPU from the decoder. With the
flag, the media tasks move to priority 2 and audio to 3. HTTP and Wi-Fi stay
at 1, so the verify only runs when video and UI are waiting.

**Expected:** video and UI unaffected by verify. Verify slows under load
(OTA speed is second priority). The CPU-load numbers stay high while
polling is still on, because the spin still counts as load.

**Change:** `platform/cc35xx/bringup.h` (`CC35_PRIO_MEDIA`,
`CC35_PRIO_AUDIO`), used in `bringup.c` (console), `lvport.c` (LVGL),
`asset_xflash.c` (stream producer) and `audio_i2s.c`.

Results: [head-to-head](#head-to-head-results-board-2x-2026-11-27).

## V4. Both (`CC35_HSM_BLOCKING=1 CC35_MEDIA_PRIO=1`)

Same procedure, both flags set.

## Head-to-head results (board #2X, 2026-11-27)

Same image apart from the two flags, same Tira link, 3 runs per row, 30 s
windows, 5 s clip every 5 s, fan 60%. A dropped frame is a period over
50 ms. "Late" counts frames that finished after their deadline by any
amount. Ranges are min–max over the 3 runs. Raw data:
`build/bench/d9-matrix` (V1), `x2-hsm-blocking`, `x3-media-prio`, `x4-both`.
All four were regraded offline with the current `benchrun.grade()`. Dropped
and late counts are summed over the plays in each run.

| Scenario, cap | Metric | V1 baseline | V2 HSM blocking | V3 media prio | V4 both |
|---|---|---|---|---|---|
| B2, no OTA | dropped / late | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| B3, 250 | verify KB/s, peak CPU | 247–249, 39–40% | 247–249, 40–41% | 248–249, 39–40% | 248–249, 40–41% |
| B3, none | verify KB/s, peak CPU, avg idle | 577–586, 98–99%, 8–9% | 534–564, 98%, 10–12% | 562–582, 95–99%, 8% | 515–563, 98–99%, 10–11% |
| T1, 250 | dropped (of 900–1,200) | 78–94 | 87–102 | **14–23** | **13–19** |
| T1, 250 | late frames | 532–546 | 543–557 | 234–294 | 245–249 |
| T1, 250 | worst decode | 44–49 ms | 46–59 ms | 30–41 ms | 32–40 ms |
| T1, 250 | verify KB/s, peak CPU | 246–248, 79–80% | 240–247, 80–82% | 240–242, 80–81% | 238–242, 80% |
| T1, none | dropped / verify KB/s | 17–24 / 395–401 | 12–22 / 380–385 | 12–21 / 346–368 | 16–23 / 342–353 |
| T2, 250 | dropped (of 900–1,200) | 59–62 | 46–58 | **40–46** | **37–43** |
| T2, 250 | late frames | 895–910 | 693–708 | 287–308 | 301–307 |
| T2, 250 | verify KB/s, peak CPU | 243–244, 88% | 241–243, 88–89% | 232–236, 88–89% | 231–235, 89% |
| T2, 250 | audio underruns | 0 | 0 | 0 | 0 |
| T2, none | dropped / underruns / verify KB/s | 99–110 / 1–2 / 352–357 | 74–88 / 0–1 / 323–340 | 34–36 / 1 / 305–312 | 35–39 / 0–1 / 292–302 |

**What each change does:**

- **V2, HSM blocking alone: no real effect.** CPU load is unchanged (98–100%
  uncapped), dropped frames are about the same, and uncapped verify is ~5%
  slower (wake-up latency). So the verify's CPU time is *not* spent waiting on
  the HSM. It is CPU work: the HSM driver's per-operation setup (token
  build, mailbox, key load, done twice per chunk), the SIV code, the Wi-Fi
  receive copies (CPU-bounce HIF) and lwIP. Blocking would only free time
  that wasn't being spent.
- **V3, media priority: the change that matters.** At the 250 KB/s cap,
  dropped frames fall 4–5× in T1 (78–94 → 14–23) and by about a third in T2
  (59–62 → 40–46). Late frames halve or better, and the worst decode drops
  from 44–49 ms to 30–41 ms. The cost is about 3% of verify speed under load
  (246 → 241 KB/s in T1). That's the right trade for the demo.
- **V4 = V3.** Blocking adds nothing on top of the priority change.
- **Not zero yet.** With media at priority 2, frames still drop under verify.
  The likely reason (from the SDK config, not measured): the network
  receive path runs *above* the media tasks. lwIP's `tcpip` thread is
  priority 7 (`lwipopts.h:415`), and with the CPU-bounce HIF the received
  bytes are copied by the CPU in the Wi-Fi driver path. Every received
  packet preempts the decoder, whatever the HTTP worker's priority.
- **The 80% CPU criterion fails in T1/T2 in every variant** (80–89% at the
  cap). Decode, LVGL, audio and a verified 2 Mbit/s download don't fit
  under 80% on this chip as built.
- **Fan RPM within 2%** passes in some runs and fails in others in every
  variant (worst 2.6–4.1%). It's near the limit, not a clear regression.

### Per-second fps (computed offline from the 1 s SYS frame counter)

Min / mean / max over all seconds that lie fully inside a play, 3 runs:

| Scenario, cap | V1 baseline | V2 HSM blocking | V3 media prio | V4 both |
|---|---|---|---|---|
| B2, no OTA | 29.0 / 29.95 / 31.0 | 29.0 / 30.02 / 31.0 | 29.0 / 30.01 / 31.0 | 29.6 / 29.99 / 30.0 |
| T1, 250 | 29.1 / 30.02 / 31.6 | 28.9 / 30.01 / 31.1 | 28.9 / 30.04 / 31.0 | 28.9 / 30.03 / 31.0 |
| T2, 250 | 28.5 / 29.78 / 31.1 | 28.7 / 29.80 / 31.5 | 29.0 / 30.04 / 31.1 | 28.6 / 30.01 / 31.1 |
| T1, none | 25.5 / 26.4 / 27.3 (3 s) | 23.9 / 27.6 / 32.7 | 29.6 / 29.9 / 30.0 (3 s) | 26.3 / 29.8 / 31.4 |
| T2, none | 24.6 / 30.4 / 35.8 | 22.8 / 26.2 / 41.2 | 29.6 / 30.0 / 30.5 | 26.0 / 29.7 / 31.2 |

At the cap, every variant holds 29–31 fps per second, yet the baseline
drops 59–94 frames per run. The player keeps a 30 fps schedule and catches
up after a late frame, so a second with a long gap still counts 29–30
frames. Per-second fps hides the stutter. Uncapped rows with "(3 s)" got
only 3 SYS samples, because the reporting task (priority 0) starves at 100%
CPU.

**Client requirement (owner, 2026-11-27):** 30 fps is asked for, and 29 fps
is good enough. Jitter and scattered long gaps matter more than the average.

## Method audit (2026-11-27)

What today's runs got wrong or can't show, and the fix for each. The fixes
are task D9b (`docs/tasks/D9b.md`).

| # | Problem | Evidence | Fix |
|---|---|---|---|
| A1 | Per-second and per-play fps hide stutter. The player catches up after a late frame | Above: 29–31 fps with 59–94 drops per run | Per-frame gap statistics per play: fps mean/p5/p1/min, gap p50/p95/p99/max, jitter (stddev, p99−p50), gaps over 50 and 66 ms |
| A2 | Long gaps can't be traced to a cause; the lwIP-priority explanation is a guess | No timeline | A frame and OTA-event timeline in RAM, dumped after each run (not printed live) |
| A3 | The reporting task is priority 0 and starves under load | 3 SYS samples in some uncapped runs | Run SYS sampling above the media tasks, keep its work small, and measure its cost |
| A4 | It's unknown which task uses the 80–89% CPU | Only total idle | Capture `SYS CPU` per task in every run |
| A5 | Variants ran in one pass (V2, V3, V4) after the baseline. Wi-Fi drift over the evening isn't controlled | One order only | A/B/A ordering across builds, baseline repeated; RSSI and Wi-Fi stats per run |
| A6 | 3 × 30 s per row (~2,700 frames) is thin for p1/min | — | Longer windows or more runs where the tail matters |
| A7 | Only the synthetic high-motion clip | `v_motion` | Add a real clip cut from the owner's reference video |
| A8 | Metric bugs found on the board: 33.3 ms threshold, "≥ 30 fps" check, fan glitch edges | Fixed in `03ad948` | Keep unit tests on recorded board transcripts |
| A9 | Per-frame measurement could perturb the result | — | Not printed per frame. Cost is a timestamp, a few adds and one store per frame (~0.002% CPU, estimate), and is measured with `SYS CPU` |

## Metrics (D9b)

- `ASSET PLAY` reports the number of gaps (`periods`), population SD, min,
  mean, p50/p95/p99 and max in µs. A gap runs between completed video
  frames within the play. `over50` counts gaps strictly above 50,000 µs
  and `over66` counts gaps strictly above 66,667 µs. Jitter is the gap
  SD and the p99−p50 spread.
- Per-frame FPS mean, p5, p1 and minimum are 1,000,000 divided by the
  mean, p95, p99 and maximum gap respectively. The comparison uses all
  decoded gaps for a complete trace. With per-play summaries alone it
  reports the worst p5/p1 across plays, a gap-weighted mean and pooled SD.
- One-second video FPS uses adjacent SYS `video_frames` snapshots whose
  entire 750–1,250 ms interval lies within one `play_t_ms` window.
  D9 transcripts without playback timestamps use host timestamps.
- Proposed video pass rule for owner confirmation is minimum one-second
  FPS ≥ 29, gap p99 ≤ 40 ms and zero gaps above 66,667 µs.
  Comparisons regrade with the current `benchrun.grade()` criteria.
- The CPU table shows each run's highest scheduler shares and
  `sys_log` separately. Compare the start/end Wi-Fi RSSI, channel and
  receive counters in the run CSV before attributing a change to the
  build. Repeated variants show the last step's means minus the first
  step's means under the same scenario, cap and payload.

The trace CSV uses time relative to the first retained RTC timestamp.
For each frame gap above 50 ms the report counts event types in the
preceding 100 ms, ending just before that frame completed. A verify
start denotes a fully assembled chunk. Verify end gives its duration
and HTTP reads give byte counts. Look for starts, ends and reads
around repeated long gaps in the CSV. An operation already in progress
can have its start outside the lookback window. A ring wrap drops the
oldest records and the report shows how many were overwritten. Trace
timing can establish the order of events. It takes a controlled run
to establish what caused a gap.

Run a controlled V1/V3/V1 comparison using the
[D9b board handoff](tasks/D9b-board-handoff.md).

## A/B/A with per-frame metrics: V1 → V3 → V1 (board #2X, 2026-11-27, D9b)

Session `build/bench/d9b-v1-v3-v1/`: steps 01-V1, 02-V3, 03-V1. Scenarios
B2, T1 and T2 at 250 KB/s, 2 runs × 30 s each, 5 s `v_motion` clip every
5 s, fan 60%, Tira at RSSI -23 to -33 dBm. Table:
`build/bench/d9b-v1-v3-v1/head-to-head.md` (`tools/bench_compare.py`).
Frame fps is 1e6 / frame gap: p5 and p1 are the 5% and 1% slowest frames,
min is the single slowest. Jitter is the gap standard deviation.

| Scenario | Variant (step) | Dropped (>50 ms) per run, of ~900 | >66 ms | Frame fps mean / p5 / p1 / min | Jitter SD | Gap p99−p50 | Late | Worst decode | Verify KB/s |
|---|---|---:|---:|---|---:|---:|---:|---:|---:|
| B2, no OTA | V1 (1) | 0 / 0 | 0 | 30.02 / 27.37 / 27.1 / 26.4–26.5 | 1.36 ms | 3.6 ms | 0 | 14 ms | — |
| B2 | V3 (2) | 0 / 0 | 0 | 30.02 / 27.37 / 27.1–27.2 / 26.1–26.6 | 1.35 ms | 3.4–3.5 ms | 0 | 14 ms | — |
| B2 | V1 (3) | 0 / 0 | 0 | 30.02 / 27.37 / 26.8–26.9 / 25.5–26.4 | 1.34–1.38 ms | 3.9–4.0 ms | 0 | 14 ms | — |
| T1, 250 | V1 (1) | 107 / 107 | 0–1 | 30.0 / 19.2–19.3 / 17.8–17.9 / 14.8–15.4 | 9.8–10.0 ms | 27 ms | 572–576 | 45 ms | 246 |
| T1 | V3 (2) | 16 / 33 | 0 | 30.0 / 20.3–20.6 / 19.4–19.7 / 17.5–17.9 | 9.3–9.8 ms | 21 ms | 246–275 | 30–32 ms | 240 |
| T1 | V1 (3) | 113 / 103 | 0 | 30.0 / 19.2–19.4 / 17.8–17.9 / 15.2–15.5 | 9.8–9.9 ms | 27 ms | 557–565 | 45–51 ms | 246 |
| T2, 250 | V1 (1) | 43 / 62 | 1 / 1 | 29.9 / 19.4–20.1 / 17.3–17.6 / 14.3–14.8 | 9.6–9.7 ms | 28–29 ms | 740–750 | 52 ms | 241–242 |
| T2 | V3 (2) | 54 / 53 | 0 | 30.0 / 20.0 / 18.7–18.9 / 15.3–16.0 | 9.3–9.4 ms | 21–22 ms | 318–327 | 33–44 ms | 233 |
| T2 | V1 (3) | 60 / 47 | 0 / 1 | 29.8–29.9 / 19.6–19.9 / 17.9–18.0 / 14.6–16.2 | 9.5–9.7 ms | 26–27 ms | 731–745 | 46–52 ms | 242 |

**Drift is small.** V1 step 1 vs step 3: dropped frames ±1 per run, p1
fps ±0.5, jitter ±60 µs. So the V3 differences below are real.

**What per-frame metrics show that averages hid:**

- **With no OTA (B2), playback is smooth but not perfect:** jitter 1.35 ms,
  the slowest 5% of frames at 27.4 fps (36.5 ms gaps), the slowest frame at
  ~26 fps. That's the player's pacing: it sleeps in whole 1 ms RTOS ticks,
  then spins. This is the floor any OTA result is measured against.
- **Under OTA at the cap, jitter grows 7×** (to 9.3–10 ms). The slowest 5%
  of frames run at about 19–20 fps and the slowest at about 15 fps, while the
  mean stays at 30.0. That's the stutter the per-second numbers hid.
- **V3 (media priority) cuts drops in T1 4–6×** (107–113 → 16–33 per run),
  late frames by about half, the worst decode from 45–51 to 30–32 ms, and gap
  p99−p50 from 27 to 21 ms. **It doesn't narrow the jitter** (SD 9.3–9.8 vs
  9.8–10.0 ms), and p5 fps rises only 19.3 → 20.5. Gaps move from just over
  50 ms to the 40–50 ms band, with fewer crossing the line.
- **In T2, V3 helps much less:** drops 43–62 → 53–54, p1 fps +1. Audio
  (9% CPU) adds a third competitor.

**Where the CPU goes** (`SYS CPU`, T1 at 250 KB/s, both variants alike):

| Task | CPU | Priority |
|---|---:|---|
| Video player (`lcd_console`) | 33–35% | 1 (V1), 2 (V3) |
| OTA verify (`http`: HTTP, SIV, HSM driver) | 23–25% | 1 |
| Wi-Fi driver `transport` (CPU-bounce HIF copies) | 11% | **7** (SDK `TRANSPORT_THREAD_PRIORITY`, `init_host.h:136`) |
| lwIP `tcpip` | 3.3% | **7** (`lwipopts.h:415`) |
| Audio (T2 only) | 9% | 2 (V1), 3 (V3) |
| Idle | 22–26% (T1), 16–19% (T2) | 0 |
| Stats task `sys_log` | 0.3% | 4 |

About **14% of CPU runs at priority 7**, above the media tasks in every
variant. That's the receive path V3 can't move. Verify itself costs about
**1% CPU per 10 KB/s** (24% at 250 KB/s).

**Timeline:** every gap over 50 ms has about six chunk verifications and
17 HTTP reads in the preceding 100 ms. At 250 KB/s that's just the steady
rate (6 chunks of 4 KiB per 100 ms), so the trace doesn't single out one
event. A useful next step for the trace report: compare those counts
against normal frames, and show whether a verify call or a Wi-Fi burst
overlaps the gap itself.

## V3 → V5 → V10 → V3 (board #2X, 2026-11-27)

Session `build/bench/d9b-v3-v5-v10-v3/`, same setup as the V1/V3 session:
B2, T1 and T2 at 250 KB/s, 2 runs × 30 s, 5 s `v_motion` every 5 s, fan 60%,
RSSI -20 to -25 dBm. Table: `head-to-head.md` in that directory.

- **V5** (`CC35_MEDIA_PRIO=2`): video player, LVGL and the stream producer at
  priority 8 and audio at 9, above the SDK receive path (Wi-Fi `transport`
  and lwIP `tcpip` at 7, event thread at 8).
- **V10** (`CC35_MEDIA_PRIO=1 CC35_WIFI_BOUNCE_CPU=0`): V3 with the stock SDK
  Wi-Fi HIF (uDMA/XMEM) instead of CPU copies.

| Scenario, 250 KB/s | Variant (step) | Dropped (>50 ms) / >66 ms per run | Frame fps mean / p5 / p1 / min | Jitter SD | Late | Worst decode | Verify KB/s | Peak CPU | Audio underruns |
|---|---|---|---|---:|---:|---:|---:|---:|---:|
| B2, no OTA | V3 (1, 4) | 0 / 0 | 30.0 / 27.4 / 26.9–27.2 / 26.1–26.5 | 1.36–1.38 ms | 0 | 14 ms | — | 38–41% | — |
| B2 | V5 (2) | 0 / 0 | 30.0 / 27.4 / 27.3 / **27.1–27.2** | **1.29 ms** | 0 | 12 ms | — | 38–39% | — |
| B2 | V10 (3) | 0 / 0 | 30.0 / 27.4 / 26.7 / 26.2 | 1.47–1.48 ms | 0 | 15 ms | — | 39% | — |
| T1 | V3 (1) | 28–33 / 0 | 30.0 / 20.2–20.3 / 19.2 / 16.9–17.2 | 9.6–9.7 ms | 256–259 | 31 ms | 240 | 80–81% | — |
| T1 | **V5 (2)** | **0 / 0** | **30.0 / 27.4 / 27.2 / 27.0** | **1.29 ms** | **0** | 12 ms | 226–227 | 79% | — |
| T1 | V10 (3) | 140–141 / 2–3 | 30.0 / 18.8–19.0 / 17.6–17.8 / 13.4–13.9 | 11.1 ms | 402–404 | 40–53 ms | 230 | 83–84% | — |
| T1 | V3 (4) | 28 / 0 | 30.0 / 20.3 / 19.3–19.4 / 17.0–17.6 | 9.6–9.8 ms | 266–268 | 38–40 ms | 240–241 | 79–80% | — |
| T2 | V3 (1) | 44–61 / 0 | 30.0 / 19.8–20.1 / 18.7–18.8 / 15.4–15.8 | 9.4–9.5 ms | 325–328 | 44 ms | 233–234 | 89% | 0–1 |
| T2 | **V5 (2)** | **0 / 0** | **30.0 / 27.4–27.5 / 26.6–27.2 / 26.2–26.4** | **1.42–1.44 ms** | **0** | 14 ms | 209–210 | 87–88% | **0** |
| T2 | V10 (3) | 162–165 / 2–5 | 30.0 / 18.2 / 16.9–17.2 / 13.0–13.5 | 11.7 ms | 530–531 | 52–53 ms | 220 | 91–92% | **7–8** |
| T2 | V3 (4) | 45–57 / 0 | 30.0 / 20.0 / 18.8–19.2 / 15.4–15.5 | 9.2–9.4 ms | 314–319 | 34–44 ms | 233 | 88–89% | 0–1 |

**Drift is small.** V3 at steps 1 and 4: dropped −2.5 (T1) / −1.5 (T2) per
run, p1 fps ±0.2, jitter ±0.1 ms.

**V5 removes the OTA's effect on video entirely at the 250 KB/s cap.** In
both T1 and T2 the per-frame numbers equal B2 with no OTA: 0 drops, jitter
1.29–1.44 ms, slowest frame 26–27 fps. Audio has 0 underruns. The price is
OTA speed under load: 226 KB/s with video (−6% vs V3) and 209 KB/s with
video and audio (−10%). Both stay well above the 1 Mbit/s (125 KB/s)
requirement. Peak CPU is unchanged (79% / 87–88%), because the same work
still runs; it just waits for the video. **This answers the residual-stutter
question: the remaining hitches in V3 came from the SDK receive path at
priority 7.**

**V10 is worse than V3 on every count:** 4–5× the drops, 7–8 audio
underruns per run in T2, worst decode up to 53 ms. The stock HIF path costs
*more* CPU in `transport` (15% vs 11% with CPU copies). Rejected; the
CPU-bounce HIF stays (as doom_cc35 concluded).

**Fan-deviation note (runner bug):** V5's T1/T2 runs report 5.4–5.9% fan
deviation, but the measured RPM matches V3 (3,150–3,207 in every run). The
session setpoint for V5 read 3,029 RPM, against 3,166 for V3. It was measured
too soon after the reflash, before the fan settled. Fix: in `benchrun`,
settle longer and check that the setpoint window is stable before using it.

**V5 risks to check before adopting it as the default:**
- Media at priority 8–9 can starve Wi-Fi and lwIP while video plays. Watch
  TCP stalls and timeouts over long runs and uncapped OTA.
- The stats task at 4 now runs below media; its CPU stayed at 0.3%.
- The FreeRTOS timer task is at 9, equal to audio.
- Audio at 9 is the top application priority.

## V5 soak and adoption (board #2X, 2026-11-27)

Sessions `build/bench/v5-soak-long/` (B3 and T1, 2 runs × 120 s, caps 250
and none) and `build/bench/v5-soak-t2/` (T2, 4 runs × 55 s, caps 250 and
none). Same clip and fan setup. Setpoint settled in 12–16 s with the fixed
runner.

| Scenario | Verifies OK / failed | Verify KB/s, 250 cap / uncapped | Dropped (>50 ms) | Longest gap | Jitter SD | Audio underruns | LCD timeouts / SPI errors |
|---|---|---|---:|---:|---:|---:|---|
| B3 (OTA only) | 106 / 0 | 240–249 / 550–568 | — | — | — | — | 0 / 0 |
| T1 (24–25 plays per run) | 76 / 0 | 224–228 / 334–345 | **0** | 37.4 ms | 1.33 ms | — | 0 / 0 |
| T2 (12 plays per run) | 64 / 0 | 207–212 / 265–283 | **0** | 39.1 ms | 1.55 ms | **0** | 0 / 0 |

- **No starvation failure:** 246 verifies, 0 failed or interrupted, uncapped
  included. Under video, verify chunks wait for the CPU. "Stalls" (chunks
  over 33 ms) run 100–650 per run, the slowest chunk 64–151 ms. That's the
  intended trade.
- **Video is unaffected even uncapped** at 100% CPU.
- "Tone covers the window" fails in every T2 run with 0 underruns: the 55 s
  window plus the last verify's tail outlasts the 60 s tone. Test setup, not
  audio. Use ≤ 45 s T2 windows.
- "Fan within 2%" fails on single samples. Averages are within 0.3–1.1% of
  the setpoint; single 100 ms samples reach +4% / −3%. A fan can't swing 4% in
  100 ms, so this is tach noise. Follow-up: grade the fan on 1 s averages or the
  p1/p99 range instead of the raw min/max.

**Decision (owner, 2026-11-27): V5 is the product default.** The makefile
sets `CC35_MEDIA_PRIO ?= 2` for product builds; lite keeps 0, its
board-verified O1b2 priorities. `tools/bench_ab.py` defaults variants to 2;
name `CC35_MEDIA_PRIO=0` for the old baseline.

## Optimization backlog

In expected order of value for fps (owner: "most of the things sound worth
looking into", 2026-11-27). Each is one flag and one head-to-head against V3.
After the D9b run, V10 (stock HIF: removes the 11% `transport` copy work
at priority 7) and V5 (media above priority 7) target the receive path
directly. V8 targets the 24% verify cost. A pacing fix (sleep to the
deadline with a sub-tick timer instead of whole ticks) would tighten the
1.35 ms B2 floor.

| ID | Change | Why |
|---|---|---|
| V5 | Media tasks above the network stack (priority 8, above lwIP `tcpip` at 7) | V3 put media above the OTA task, but the receive path still preempts the decoder. OTA may slow or stall; watch TCP timeouts |
| V6 | One frame of decode look-ahead in the player | A gap shorter than one frame (33 ms) becomes invisible. Costs one 115 KB frame buffer in DMA-reachable RAM; needs a memory plan |
| V7 | Smoother receive: smaller reads, smaller TCP window, finer pacing than sleep-then-burst | Bursts hit the decoder in clumps |
| V8 | Fewer HSM operations: 16 KiB chunks, out-of-place decrypt | V2 shows the HSM driver path costs CPU, not waiting time |
| V9 | Cap 125 KB/s (still 1 Mbit/s) | Half the network work |
| V10 | Stock SDK HIF (`CC35_WIFI_BOUNCE_CPU=0`, uDMA instead of CPU copies; benchmark-spec E8) | Removes the receive copies from the CPU. Earlier it stalled up to 280 ms |
| Later | Install phase on 16 MB: pre-erase before video (benchmark-spec E6) | Each sector erase masks interrupts for 26–46 ms, a guaranteed hitch |

## Head-to-head procedure

For each build (baseline, V2, V3, V4), output dirs `build/bench/d9-matrix` (V1), `x2-hsm-blocking`, `x3-media-prio`, `x4-both`:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_SIV_OTA=1 CC35_HSM_BLOCKING=<0|1> CC35_MEDIA_PRIO=<0|1>'
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
python -B tools/wifi.py --port COM17 --credentials build/wifi-tira.json join
python -B tools/benchrun.py --port COM17 --ip <ip> --siv build/bench/containers/verify-product.siv --image build/fw/toolbox/primary_vendor_image.sign.bin --pack build/assets-test.bin --scenarios B2 B3 T1 T2 --out build/bench/<experiment>
```

`BENCH INFO` reports `hsm=polling|blocking prio=shared|media`, and the
runner stores it in `summary.json`. The build audit still stops on the
accepted 64 KiB headroom exception for this test image.

## VP1 video pipeline

Use V5 (`CC35_MEDIA_PRIO=2`) in both arms. Record the all-default VP1
transport with profiling enabled before trying optimizations. Keep the SPI
clock, firmware flags outside VP1, OTA payload and cap, panel, fan setting,
Wi-Fi setup and clip fixed within each comparison.

| Flag | Default | Experimental settings |
|---|---|---|
| `CC35_VIDEO_PROFILE` | `0` | `1` adds `ASSET VP1`, `MEM BENCH` and the video pixel test |
| `CC35_LZ4_FAST` | `0`, bundled LZ4 at `LVGL_OPT` (normally `-Oz`) | `1` builds that file at `-O2`. `2` selects the project block decoder at `-O2` with the bundled decoder for edge cases |
| `CC35_VIDEO_PREFETCH` | `0`, direct reads | `cpu` stages each compressed PSRAM band into DMEM before decoding it. `udma` starts a memory-only NS copy of the following band when it fits in a staging slot |
| `CC35_VIDEO_XFER` | `host8`, 8-bit DTCM | `host16dmem` uses host DMA from DMEM with a measured RGB565 swap. `hdr32` enables the probe and plays via host8 |

Run `MEM BENCH` with the stock decoder and repeat with `CC35_LZ4_FAST=1`
and `=2`. Compare the same LZ4 input, output CRC and cold/warm state
for each memory pair, first without and then with a single SPI band
in flight. Check the start/end `spi_busy` flags for overlap. The DMA source is in the
opposite memory region from the decode destination. Its printed name
lets readers account for that difference.

Then isolate prefetch and transfer changes with one play per variant.
Keep `CC35_VIDEO_PROFILE=1` in both arms when comparing phase timings.
`ASSET VP1` reports average and maximum microseconds per completed frame
for LZ4, SKIP/RAW, handoff, SPI wait, pacing sleep, swap and prefetch.
SPI wait is task time inside wait calls, including the drain at frame end.
It overlaps the wire transfer and does not report total time on the wire.
The timing clock is the existing `prof_cycles` source. Record the
`TIMEBASE` boot line with the results.

After the single-flag comparisons, use A/B/A with the best measured
combination on synthetic and 4-bit real video. Compare player CPU, p99
gap, gaps above 50 ms, verify rate and peak CPU at the same OTA cap.
Keep the profile rows in the report and track uDMA hits, errors and
fallbacks. Steps and commands are in the [VP1 board handoff](tasks/VP1-board-handoff.md).

| Clip | Variant | Scenario | Player CPU % | LZ4 avg/max µs | SPI wait avg/max µs | Swap avg/max µs | Prefetch hits/fallbacks | Gap p99 ms | >50 ms | Verify KB/s |
|---|---|---|---:|---|---|---|---|---:|---:|---:|
| Synthetic | Stock / candidate | B2 / T1 | | | | | | | | |
| Real 4-bit | Stock / candidate | B2 / T1 | | | | | | | | |

### VP1 single-variant sweep (board #2X, 2026-11-28)

`build/bench/vp1-sweep/`. One build per row: `CC35_SIV_OTA=1
CC35_MEDIA_PRIO=2 CC35_VIDEO_PROFILE=1` plus the listed flag. No OTA, UI
paused. Clips: synthetic `v_motion` (1.46 MB pack, 9.2 KB/frame compressed)
and the owner's real clip `v_real` (YouTube cut, first 5 s, `--bits 4
--denoise 6:4:9:7`, 4.10 MB, 27.2 KB/frame compressed). All plays: 150
frames, 29.999–30.000 fps, 0 errors.

**MEM BENCH, one 240×34 band (16,320 B out), stock decoder:**

| Compressed source → output | LZ4 output MB/s, synthetic band | With SPI DMA running alongside |
|---|---:|---:|
| DTCM → DTCM | 9.47 | 9.47 |
| DMEM → DTCM | 8.67 | 8.68 |
| PSRAM → DTCM | 8.98 (cold) / 9.47 (warm) | 8.73 / 9.48 |
| any → DMEM | 5.20–5.55 | 5.25–5.51 |

- **The compressed source doesn't matter.** PSRAM is as fast as DTCM: the
  input is small and cached. So prefetch has nothing to win.
- **The SPI DMA doesn't slow the decoder** (identical with and without a
  band in flight). Fewer DMA bus beats can't speed up decode.
- **Writing into DMEM is ~40% slower** (80 MHz memory).
- Real-clip band: stock 5.71 MB/s, `CC35_LZ4_FAST=1` 5.67 MB/s,
  **`CC35_LZ4_FAST=2` 17.30 MB/s**, all with the same output CRC.

**Per-frame decode in playback (`ASSET VP1`, average / max µs):**

| Variant | Synthetic LZ4 | Real-clip LZ4 | Extra cost | Verdict |
|---|---|---|---|---|
| stock | 10,363 / 11,545 | 21,047 / 24,770 (≈63% CPU) | — | baseline |
| `CC35_LZ4_FAST=1` (bundled at `-O2`) | 10,133 / 11,644 | 21,144 / 24,974 | — | no gain |
| **`CC35_LZ4_FAST=2` (custom M33 decoder)** | **2,565 / 3,053** | **8,001 / 10,133 (≈24% CPU)** | — | **4× / 2.6× faster** |
| `CC35_VIDEO_PREFETCH=cpu` | 10,571 / 11,898 | 22,647 / 26,120 | copy 1,125 / 3,190 µs | slower |
| `CC35_VIDEO_PREFETCH=udma` | 10,660 / 11,980 | 22,784 / 26,773 | 304 / 439 µs | no gain. **Build fails the DMEM static-margin audit** ("Insufficient DMEM static margin"); flashed for this test only |
| `CC35_VIDEO_XFER=host16dmem` | 17,428 / 19,339 | (not captured) | swap 2,347 µs | slower, and **frozen on screen**: see below |

**host16dmem shows only the first frame.** With this build the panel kept
the first video frame. The firmware reported 600 frames sent at 30.000 fps,
0 errors and 0 LCD timeouts. The stock 8-bit build plays the same pack
correctly on the same board (owner, 2026-11-28). Cause not investigated.
Suspected: the per-band window commands (CASET/RASET/RAMWR) go out while the
SPI is still in 16-bit frames, so the panel ignores the pixel data after
the first frame. Rejected anyway on speed (decoding into DMEM is 40% slower
than the DMA saves). **Lesson: display changes need a visual check; the
logs can't see the panel.**

**`CC35_LZ4_FAST=2` visual check:** real clip, 3 loops (450 frames), the
owner watched: "very smooth". 8.0 ms decode average, 0 late.

`hdr32` (`TXFHDR32`) wasn't run. The bench shows DMA bus traffic doesn't
slow the decoder, so it has no CPU benefit to offer. Kept as a probe only.

### VP1 A/B/A: stock vs `CC35_LZ4_FAST=2` (board #2X, 2026-11-28)

`build/bench/vp1-synthetic/` and `build/bench/vp1-real/`: A (stock) → B
(`CC35_LZ4_FAST=2`) → A. Both arms use `CC35_SIV_OTA=1 CC35_MEDIA_PRIO=2
CC35_VIDEO_PROFILE=1`. B2 and T1 at 250 KB/s, 2 runs × 20 s. Clip played
every 5 s. Tables: `head-to-head.md` in each directory. Drift between the
two A steps: jitter ±7 µs, verify ±0.5 KB/s, peak CPU ±1 pp.

| Clip, scenario | Metric | A stock (steps 1, 3) | **B custom LZ4** |
|---|---|---|---|
| Synthetic, B2 | Peak CPU / worst decode | 38–39% / 11.7–12.0 ms | **17–20% / 3.1–3.3 ms** |
| Synthetic, T1 | Peak CPU / verify KB/s | 80–81% / 220–221 | **60% / 241** |
| Real 4-bit, B2 | Peak CPU / worst decode | 74–75% / 24.5–24.9 ms | **34% / 9.8–9.9 ms** |
| **Real 4-bit, T1** | **Peak CPU / verify KB/s** | **99.3–99.6% / 135–137** | **77% / 227** |
| Real 4-bit, B2 / T1 | Jitter SD | 3.25–3.31 ms | 2.85–2.89 ms |
| All | Late frames / per-second fps | 0 / 29–30 | 0 / 29–30 |

- With stock LZ4, the real clip plus a capped OTA ran the CPU at 99.5%, and
  verify fell to 135 KB/s, barely above the 125 KB/s requirement. V5 kept the
  video smooth at the OTA's expense. With the custom decoder, 23% of the CPU is
  spare and verify runs at 227 KB/s.
- Synthetic frame fps is identical in both arms (0 drops, 27 fps worst
  frame). The decoder change shows up in CPU and OTA speed, not fps, because
  V5 already protects the video.
- **Real-clip "drops" are a metric artifact.** Every real-clip run shows 4–6
  gaps of about 60 ms (min frame fps 16–17), in both arms and without OTA:
  once per play. The pack has 20 SKIP bands, from identical consecutive
  frames in the source. A frame whose bands all SKIP sends nothing and records
  no gap, so the next gap spans two slots. Fix in the player's gap
  accounting: count an all-SKIP frame as presented at its slot.

### VP1b product default and held frames

Product builds default to `CC35_LZ4_FAST=2`. The decoder handles short blocks,
blocks over 64 KiB, and in-place decoding while preserving the bundled
decoder's error positions. It is built at `-Oz` with unaligned word access
and has no bundled fallback. `CC35_LZ4_FAST=0` selects the bundled baseline.
`BENCH INFO` reports the effective value in `lz4_fast`.

The unsigned default's main FLASH increased from 1,733,812 B to 1,733,844 B.
Adding the 6,848 B signing estimate gives 1,740,692 B. The 1,806,336 B app
slot leaves 65,644 B, or 108 B above the 65,536 B floor. See the
[memory map](memory-map.md#vp1b-product-decoder) for the variant footprints.

LVGL's compressed binary image path is gated by `LV_BIN_DECODER_RAM_LOAD`,
which is off. The asset packs use their own format, and the bundled LZ4
object is discarded from the default product link. Disabling `LV_USE_LZ4`
in a comparison build saved 0 B, so the shared configuration remains as
before. The simulator still links the bundled codec for asset packs.

The video-only player records an all-SKIP frame at the end of its pacing
wait. The histogram and benchmark trace receive the same gap from the
previous presentation. Frames that send pixels are timed at SPI
completion. The A/V player already schedules due frames from the audio clock.

`host16dmem` stays available with a build warning for board #2X. The freeze
remains open. The current window command path switches the SPI to 8-bit
frames for commands and restores the pixel width afterward. The makefile
rejects uDMA prefetch with the DMEM static-margin audit reason. CPU
prefetch remains selectable.

### VP1b board check (board #2X, 2026-11-28, merge `71903af`)

Signed builds: the default product is 1,740,544 B with 65,792 B of headroom,
and its audit passes with 256 B to spare. Lite B is unchanged at
1,331,804 B. Benchmark build `CC35_SIV_OTA=1 CC35_VIDEO_PROFILE=1` (product
defaults now V5 priorities and the custom LZ4 decoder at `-Oz`):

- Real 4-bit clip, 3 loops (450 frames), UI paused, no OTA: LZ4 average
  **8,117 µs** (max 10,409), against 8,001 µs at `-O2` in the sweep and
  21,047 µs stock. The size build costs nothing measurable. 30.000 fps, 0 late.
- Gap metric after the all-SKIP fix: p50 33.5 ms, p99 34.0 ms, max 42.2 ms,
  SD 1.0 ms, **0 gaps over 50 ms**. Before the fix the same clip reported
  4–6 false 60 ms gaps per run.

## AV2: A/V loop gaps and the music scene

Board #2X, 2026-11-28, demo image (`CC35_DEMO=1`), the owner's `v_real` (150 frames,
30 fps, 44.1 kHz stereo PCM). `ASSET PLAY v_real 6` reported `over50=6`
(one per loop, with or without an OTA), `gap_us_min=7,959`, `gap_us_max=58,265`,
`periods=894` against 899 for `noaudio`. Late 0, dropped 0.

### Cause: three accounting and loop-wrap problems, no held video frame

1. **All-SKIP frames were timed differently from pixel frames.** The A/V player
   recorded a frame at the end of its work. A frame that sends pixels completes at SPI
   completion, about 25 ms after its slot starts (8 bands of decode plus
   transfer for a full frame). A frame whose eight bands are all SKIP sends nothing and
   completes at once. The gap before it came out as 33.3 + 25.4 = 58.7 ms
   and the gap after it as 33.3 - 25.4 = 7.9 ms, which are the board's
   `gap_us_max` and `gap_us_min` (the sum is still two periods). The VP1b fix only
   covered the video-only path (`asset_player.c`).
2. **The gap across the loop wrap was never recorded.** `sys_stats_video` got
   `next ? period : 0`, and `next` restarts at 0 in every loop, so 6 loops lost 6 gaps
   (the 5 loop boundaries and the first frame): `periods=894`. The video-only path counts
   frames over the whole play (899).
3. **Audio stopped and restarted at every loop wrap** (`audio_i2s_stop`, drain,
   `audio_i2s_start`, prime). Besides an audible gap of the stop/start time and the
   padded last 256-sample block, frame 0 of the next loop waited for it. This was
   hidden by (2) and is not in the board numbers.

The frames themselves were presented on time (`late=0`, audio-master pacing), so (1) was
not a visible hitch.

### Fix (`platform/cc35xx/av_player.c`)

- A frame that sends no pixels is stamped where a frame with the previous frame's latency
  would have completed (`frame_start + latency`). Its gaps come out one period before and
  after it. A genuinely late frame still counts: its own completion moves.
  (The video-only path keeps its VP1b rule, which stamps at the end of the slot. On
  `v_real` it gives 42/25 ms instead of 58/8, so it stays under the 50 ms threshold;
  it is not changed here.)
- The loop-wrap gap is recorded like any other (`stamped` instead of `next != 0`):
  `periods` is frames - 1 for the whole play.
- One audio session covers all loops. `audio_i2s_start(rate, loops x total, ...)` and the
  source callback maps the absolute sample position to the clip (`position % total`),
  filling a DMA block that straddles the loop point in two pieces. Each loop's video
  clock starts at `base = loop x total` samples and waits there until audio reaches it,
  so frame 0 of the next loop is due on its normal 33.3 ms slot. The stop, drain and
  restart are gone and the audio has no gap at the wrap. The watchdog allows
  loops x duration + (loops - 1) x 3 s + 3 s.
- Size cost in the default product: +64 B signed (65,824 to 65,760 B of headroom,
  224 B above the 65,536 B floor).

### Host evidence (`tests/test_av_player.c`, ctest `av_player_loop_wrap`)

The real `av_player.c` runs against a fake I2S stream (calls the audio source like the DMA
service), a fake SPI (0.3 ms decode and 2.8 ms transfer per band: a full frame takes
24.8 ms like the board) and the real gap histogram. The synthetic clip has 12 frames
(four all-SKIP frames after full frames), 44.1 kHz stereo PCM whose length is not a
multiple of 256, and plays 6 loops.

| | Before (HEAD `av_player.c`) | After |
|---|---:|---:|
| `periods` | 66 (72 - 6, the board's 894 of 900) | 71 |
| `over50` | 24 | **0** |
| gap min / max | 8.2 / 58.8 ms (board 8.0 / 58.3) | 33.0 / 34.0 ms |
| gap SD | 21.3 ms | 0.5 ms |
| audio starts | 6 | 1 |

The test also checks that every sample of the 6 loops equals the clip pattern (including
the blocks that straddle the wrap, zeros after the end), that a 60 ms SPI stall is still
counted (`max >= 60 ms`, `over50` 1 to 3), and that a single loop and a second play restart
the audio. The only failing test in `scripts/check.ps1` is `demo_gui_offscreen`
(Qt font metrics under the offscreen platform, `tools/demo_gui`; not touched here).

Board check, 2026-11-28 (commit 30e2a97), `ASSET PLAY v_real 6` with a concurrent
SIV verify at a 250 KB/s cap: `frames=900 late=0 dropped=0 underruns=0 periods=899
over50=0 gap_us_min=31086 gap_us_p99=34815 gap_us_max=34982 gap_us_sd=654`, verify
223 KB/s (`ok`). Before AV2 the same run gave `over50=6`, gap 7,959 to 58,265 us, SD 2,913.
The A/V path is now steadier than the video-only path (SD 1,007 us). Audio across the loop
wrap still needs the owner's ears.

### Music scene (`ui/lvdemos/lv_demo_music.c`)

Board: `LV SCENE music` 18.6 fps, `render_us` 48,843 per frame (93% busy), against 34
(widgets), 47 and 38 for the other scenes. Cause: 32 `lv_draw_triangle` calls. LVGL
fills a triangle through per-pixel masks over its whole bounding box, which for a bar
at 45 degrees is mostly empty, and the whole 240x214 object was invalidated each frame.

Now each bar is a convex quad scanned straight into the render band: edge tables per
bar, one scan per row, a one-pixel horizontal anti-aliasing blend at the span ends
(RGB565 and swapped RGB565) and the centre disc drawn in the same pass. LVGL has no draw
thread on the board (`LV_USE_OS` none), so draw tasks run as they are created and the
direct writes land after the background and before the note label. The simulator has
a draw thread, so there the event first drains the queue. Other color formats fall back
to `lv_draw_triangle`. Only the 207x207 square the bars can reach is invalidated.

| Simulator (Debug, 240x240, 34-row bands) | Before | After |
|---|---:|---:|
| `--bench 300 --scene music` avg per 16 ms step | 600 us | 147 us (4.1x) |
| bytes flushed per 16 ms step (bench average) | 34,240 | 25,530 (-25%) |

The simulator is only a relative guide: the board's 48.8 ms scales to about 12 ms at
the same ratio, and the per-band cost (geometry for 32 bars, about 0.1 ms per band) is
small. `tests/test_ui_lvdemos.c` renders the scene in both RGB565 byte orders and checks
that they are the same picture, with the disc and the bars in place. Size: the demo preset
grows by 1,084 B (1,764,036 B signed, 42,300 B of headroom); the default product has no
demos.

Board check, 2026-11-28: `LV SCENE music` 28.6 fps, `render_us` 11,397 (was 48,843),
`task_busy_pct` 35.8 (was 93), `pool_high` 9,020, `errors=0`. The look still needs the owner's
eyes (the direct draw assumes synchronous LVGL draw dispatch). The picture is the same purple-to-pink
rotating ring; bar tips and the disc edge are slightly less smooth than the masked triangles.

## GUI4b: cost of the CSV log's telemetry (board #2X, 2026-12-03)

Question (owner): does recording change what it measures? Same image (`0.5.0.1`, `f0b4d5d`,
`tasklog=1`), modes switched at runtime and interleaved round by round, 3 rounds,
`tools/telemetry_cost.py --runs 3 --clip v_real --loops 6`. Full table and method in
[firmware.md, SYS TASKS](firmware.md#sys-tasks-cc35_sys_tasklog1).

| Mode | CPU idle | CPU in 30 s A/V play | Snapshot suspend (play) |
|---|---:|---:|---:|
| `SYS LOG 1000` | 0.43 % | 29.42 % | |
| `SYS LOG 250` | 0.77 % | 30.09 % | |
| `SYS LOG 250 tasks` (GUI4b) | 1.21 % | 30.37 % | 36 µs |
| `SYS LOG 250 tasks=scan` (aa7701c) | 1.91 % | 30.93 % | 1,682 µs |
| `SYS CPU` at 4 Hz (GUI4) | 2.55 % | n/a | |

Result: no mode changed frames (900/900), drops, late/missed frames, audio underruns or
video p99 beyond noise. The GUI4b recording mode costs about 1 percentage point over a 1 s
stream and 0.3 points over the plain 4 Hz stream; the cheap snapshot cut the scheduler
suspension 47×. Kept as the recording mode.

### GUI5: panel polling vs always-on task stream (board #2X, 0.5.0.2, 2026-12-03)

Same method as above, `0.5.0.2` (`5a67a94`). Conditions differ from the GUI4b run: the board was on
Wi-Fi (14 tasks instead of 7) and the fan screen kept animating, so "idle" is about 37 % busy.

| Mode | CPU busy, idle board | CPU busy, A/V play | Snapshot suspend mean (max) | video p99 |
|---|---:|---:|---:|---:|
| `SYS LOG 1000` | 36.5 % | 32.0 % | | 25.84 ms |
| `SYS LOG 250` | 36.9 % | 32.8 % | | 25.90 ms |
| `SYS LOG 250 tasks` | 37.7 % | 33.3 % | 70 µs (80), play 81 µs (93) | 25.86 ms |
| `SYS LOG 250 tasks=scan` | 39.1 % | 35.1 % | 3,776 µs (4,142), play 4,397 µs (4,570) | **28.67 ms** |
| `SYS CPU` 4 Hz (GUI4) | 40.1 % | n/a | | |
| **Old panel:** `SYS LOG 500` + `SYS CPU` 1 Hz + `FAN STATUS` 4 Hz | 37.6 % | n/a (console blocked) | | |
| **GUI5 panel:** `SYS LOG 500 tasks` | **37.1 %** | 32.5 % | 71 µs (81), play 81 µs (99) | 25.96 ms |

All play runs: 900/900 frames, `over50`, `late` and underruns 0.

- The GUI5 panel costs the board less than the polling it replaced (−0.4 points idle). It replaces a
  3.8 ms scheduler suspension every second (the `SYS CPU` stack scan) with 71 µs twice a second, and it
  works during plays.
- With Wi-Fi up, the stack-scanning snapshot takes 3.8–4.6 ms. At 4 Hz during video it raises video p99
  by about 2.8 ms (28.67 vs 25.86 ms). This is the measurement changing the picture, which the cheap
  snapshot avoids.
- The snapshot cost scales with the task count: 28 → 70 µs (cheap) and 1.1 → 3.8 ms (scan) going from 7
  to 14 tasks.

## Install while a video plays: erase in the video vs pre-erased slot (board #2X, 2026-12-04)

The clients want to see the update **written** while the video plays. Until now the panel's highlight
only verified (nothing written), and the panel does not start Video during Install. This run measures both
ways of doing it with the existing app and firmware, before any change.

**Setup.** `0.5.0.3` (`eef099c`, 16 MB demo image, W25Q12PW), `v_real` from PSRAM with audio, 24 loops
(120 s). The play is started the panel's way (`SYS RESET`, `SYS LOG 250 tasks`, `LV PAUSE`,
`ASSET PLAY`). After 5 s of video, `update-0.6.0.0.siv` (4,750,176 B) is installed over Wi-Fi at the
panel's 250 KB/s cap. Raw data per run (console log with host timestamps, per-frame board trace,
summary) and the script: `build/bench/install-av-2026-12-04/` (`install_av.py`).

- **Erase in the video (`full`):** slot 2 holds the previous image (`FAILED` after a reject), so the
  install erases the whole 6.75 MB slot during the video.
- **Pre-erased (`pre`):** before the video, `update-0.6.0.0-tampered-late.siv` (bad tag in chunk 1) is
  installed. The board erases the slot, rejects chunk 1 and cleans the slot to `READY`. The real
  install then starts with `ms_start=0`. No code change was needed for this.

Between runs: reboot into the staged trial, `OTA REJECT`, `OTA REBOOT`, rejoin Wi-Fi (the PSRAM pack
survives, `restored=1`).

| Run | Erase in the video | Still picture | Install total | fps while writing | Frame p99 / worst (excl. freeze) | Late / dropped / underruns | Longest write | Data KB/s |
|---|---:|---:|---:|---:|---:|---|---:|---:|
| full1 | 17.0 s | **17.0 s** | 40.1 s | 29.97 | 34.7 / 46.1 ms | 0 / 0 / 0 | 41.7 ms | 205 |
| full2 | 17.0 s | **17.0 s** | 42.1 s | 29.96 | 34.8 / 35.2 ms | 0 / 0 / 0 | 65.3 ms | 189 |
| full4 | 17.1 s | **17.1 s** | 40.8 s | 29.95 | 34.8 / 46.7 ms | 0 / 0 / 0 | 37.9 ms | 200 |
| pre1 | 0 | 0 | 33.5 s | 29.99 | 34.7 / 49.3 ms | 0 / 0 / 0 | 43.8 ms | 141 |
| pre2b | 0 | 0 | 24.8 s | 29.98 | 34.8 / 49.2 ms | 0 / 0 / 0 | 58.4 ms | 191 |
| pre3 | 0 | 0 | 33.5 s | 29.99 | 34.7 / 49.3 ms | 0 / 0 / 0 | 55.2 ms | 141 |

Frame times are from the board trace's RTC timestamps. The one 46–49 ms frame per run falls where the
install starts writing. The pre-erase itself (no video) took 17.0 s of erase and 18.6 s in total.

- **Erase in the video freezes it for 17 s.** The install pauses audio for the slot erase (O1b2), the
  video waits on the stopped audio clock, then both resume where they stopped (the play ends 17 s later).
  Every 4 KiB sector erase masks interrupts, so the picture cannot be kept moving through it without
  the FE1 work.
- **The write phase is clean in both modes.** 30 fps, frame p99 34.8 ms, no late or dropped frames, no
  underruns, although single flash writes take up to 65 ms (the A/V player's buffering covers them).
- **Pre-erasing the slot gives an install with no visible disturbance.** This is the owner's preferred
  direction (2026-12-04), to be verified before it goes into the demo flow.
- **The W25Q12PW erases the 1,649-sector slot in 17.0–17.1 s** (about 10.3 ms per sector, 5 runs), not
  the 42–75 s extrapolated in [chip-limits #14](chip-limits.md#14-whole-slot-erase-stops-the-video-for-17-s-o1c).
  Yesterday's panel install reported `ms_start=5,626` and a 272 ms longest write. That slot state is unknown.
- **Unexplained 4.8 s receive pauses.** pre1 and pre3 (real install started 2 s after the tampered
  upload) each had one 4.8 s gap in the board's HTTP reads mid-transfer, which made them 9 s slower.
  pre2b (started minutes after its pre-erase) had none. The video was unaffected. Cause not determined.
- **The board's frame-gap counter misses the freeze.** It reported `gap_us_max` 1.88 s for the 17 s
  still picture (and `over50=1`). The gap is timed with `prof_cycles()` (`av_player.c`), not the RTC.
  Likely cause, not yet confirmed on the board: if the time base is the SysTick fallback
  (`TIMEBASE source=2` at boot), it loses the ticks masked by each sector erase, and the missing 15 s
  matches about 9 ms × 1,649 sectors. The trace's RTC timestamps are correct. A second, smaller trace
  issue: the trace stores frame 2 of every loop 25 ms later than the stamp its period uses (probably a
  SKIP-only frame, which the period stamps at the previous frame's latency), so trace timestamps show a
  58 ms gap there where the board period (33 ms) shows none.
  **Fixed in GAP1** (board #2X, 0.5.0.4 `c0f321c`, 2026-12-05, same `full` run, data in
  `build/bench/gap1-2026-12-05/full1`): the play line reports `gap_us_max=17147314` and the new
  `held_ms=17147`; the trace has `erase_start`/`erase_end` 17,097 ms apart and the 17.1 s frame with
  `capped=1` (recovered from timestamps); the stream showed `video_age_ms` rising to 17,069 during the
  freeze, then one line with `vgap_max_us=17147314` and `erase_ms=17097`. Outside the transfer the worst
  trace gap is 35.7 ms: the 58 ms loop artifact is gone. Cost unchanged against the three 12-04 runs:
  `idle_pct=53`, `gap_us_p99=34815`, decode 8,753 µs and SPI wait 15,212 µs per frame. The boot
  `TIMEBASE` line was not captured (the cause above stays unconfirmed; the RTC clock removes it either
  way).
