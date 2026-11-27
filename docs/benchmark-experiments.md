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

## Optimization backlog

In expected order of value for fps (owner: "most of the things sound worth
looking into", 2026-11-27). Each is one flag and one head-to-head against V3.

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
