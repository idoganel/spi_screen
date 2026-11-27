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

## X1. OTA verify rates and the rate cap (baseline, 2026-11-27)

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
  rises from 10.5 to 18–19 ms per frame. That leads to X2 and X3.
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

## X2. HSM blocking instead of polling (`CC35_HSM_BLOCKING=1`)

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

Results: board pending.

## X3. Video and UI above OTA (`CC35_MEDIA_PRIO=1`)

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

Results: board pending.

## X4. Both (`CC35_HSM_BLOCKING=1 CC35_MEDIA_PRIO=1`)

Results: board pending.

## Head-to-head procedure

For each build (baseline, X2, X3, X4):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-fw.ps1 -MakeVariables 'CC35_SIV_OTA=1 CC35_HSM_BLOCKING=<0|1> CC35_MEDIA_PRIO=<0|1>'
powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Serial LS4205DO
python -B tools/wifi.py --port COM17 --credentials build/wifi-tira.json join
python -B tools/benchrun.py --port COM17 --ip <ip> --siv build/bench/containers/verify-product.siv --image build/fw/toolbox/primary_vendor_image.sign.bin --pack build/assets-test.bin --scenarios B2 B3 T1 T2 --out build/bench/<experiment>
```

`BENCH INFO` reports `hsm=polling|blocking prio=shared|media`, and the
runner stores it in `summary.json`. The build audit still stops on the
accepted 64 KiB headroom exception for this test image.
