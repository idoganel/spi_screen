# CC35xx D9 benchmark results

Board measurements are pending. Populate this page from the per-run
CSV files, `summary.json`, `report.md` and `ota-extrapolation.md`.
[Board procedure](tasks/D9-board-handoff.md)

## Matrix

| Scenario | Load | Cap KB/s | Worst run | Result | Peak CPU | LVGL min / avg FPS | >33.3 ms frames | Fan deviation | OTA KB/s | Audio underruns |
|---|---|---:|---|---|---|---|---|---|---|---|
| B1 | Fan screen and PWM | — | board pending | board pending | board pending | board pending | board pending | board pending | — | — |
| B2 | B1 and stream video | — | board pending | board pending | board pending | board pending | board pending | board pending | — | — |
| B3 | Verify, LVGL paused | 250 / 0 | board pending | board pending | board pending | — | — | — | board pending | — |
| T1 | B2 and verify | 250 / 0 | board pending | board pending | board pending | board pending | board pending | board pending | board pending | — |
| T2 | T1 and tone | 250 / 0 | board pending | board pending | board pending | board pending | board pending | board pending | board pending | board pending |

Headroom conclusion, failed criteria, LCD timeouts, SPI errors and memory
minima are board pending. The pass criteria are 30 FPS and zero dropped
frames for the display scenarios with video or OTA, zero
audio underruns in T2, fan RPM within 2% through OTA in T1 and T2,
verified and uninterrupted transfers, and peak CPU below 80%.

**Dropped frame (owner decision, 2026-11-27):** a video frame period over
50 ms, which is 1.5 frame periods at 30 fps: the previous frame stayed on
screen for two slots. The first matrix used "over 33.3 ms" and is not
comparable. A 30 fps video's periods jitter around 33,333 µs, so a clean
B2 (0 late frames, 30.0 fps) still counted about 70 of 149 periods per
play over that line. The over-33.3 ms count stays in the report for
information. `late` (frames finished after their deadline by any amount)
is also reported. "Video holds 30 fps" allows 1% (29.7), because a clean
play measures 29.994–29.999.

OTA verify rates, the rate cap and the scheduling experiments are in
[benchmark experiments](benchmark-experiments.md).

## Fan curve and calibration

| Item | Result |
|---|---|
| RPM min/avg/max at 0, 10, …, 100% duty | board pending |
| Capture RPM / pad RPM at 50% and 100% | board pending |
| Settled no-load median RPM at benchmark duty | board pending |

The setpoint uses a 4 s window at the benchmark duty after 4 s settling,
with LVGL paused, audio stopped and Wi-Fi joined but idle.

## OTA size sweep

Board, 2026-11-27. B3: verify only, LVGL paused, back-to-back verifies for
30 s per size and cap, baseline build. Raw data: `build/bench/d9-sizes/`.

| Payload | Verifies | Verify at 250 KB/s | Verifies | Verify uncapped | Peak CPU uncapped |
|---|---:|---|---:|---|---:|
| 0.3 MB | 21 | 1.20–1.21 s, 248–249 KB/s | 39 | 0.49–0.53 s, 570–606 KB/s | 81% |
| 0.7 MB | 10 | 2.81–2.85 s, 245–249 KB/s | 21 | 1.20–1.23 s, 570–582 KB/s | 85% |
| 1.3 MB | 6 | 5.22–5.23 s, 248–249 KB/s | 12 | 2.24–2.28 s, 570–579 KB/s | 91% |
| Full product, 1.75 MB | 4 + 1 failed | 7.01 s, 248–249 KB/s | 10 | 3.01–3.09 s, 565–579 KB/s | 98% |

At the cap, peak CPU is 40–42% at every size. The longer the uncapped
verify, the closer its peak gets to 100%: a short one ends inside a 1 s
sampling interval.

**One failed transfer:** the 5th verify of the full-size, 250 KB/s run.
The board accepted the request, then received nothing (`http_bytes` flat
for 21 s) until the host timed out (`transport`). It is the only transport
failure in about 280 verifies across both matrices and the sweep. The cause
isn't known yet: host or Wi-Fi stall, or board TCP. Open item.

Fitted model, time = fixed + size / rate:

| Cap | Verify total | Receive (includes cap waits) | HSM crypto |
|---:|---|---|---|
| 250 KB/s | 4.01 s/MB (fixed ≈ 0) | 2.78 s/MB | 1.12 s/MB |
| none | 1.74 s/MB (fixed ≈ 0) | 0.18 s/MB | 1.45 s/MB |

Uncapped, HSM crypto is 83% of the verify time (1.45 of 1.74 s/MB) and
receive only 0.18 s/MB. The Wi-Fi link isn't the limit.

| Payload | Verify at 250 / uncapped | Erase | Install data at 250 / uncapped | Install total at 250 / uncapped |
|---|---|---|---|---|
| 6.7 MB | 26.9 / 11.7 s | 43.5 s | 26.8 / 24.8 s | 70.3 / 68.3 s |
| 11 MB | 44.2 / 19.2 s | 70.5 s | 44.0 / 40.7 s | 114.5 / 111.2 s |
| 12 MB | 48.2 / 20.9 s | 76.7 s | 48.0 / 44.4 s | 124.7 / 121.2 s |

All rows in this last table are **extrapolations**. Install total =
whole-slot erase + data phase (O1b2: 9.77 s per 1.56 MB slot and 270 KB/s
write-inclusive). It doesn't add the verify time.

The model fits elapsed time by size and cap, holds Wi-Fi and phase rates
constant, and scales erase time by slot size. It assumes a 16 MB layout.
The 11 and 12 MB rows are arithmetic only. The CC35xx runs at most 8 MB of
code from flash (the other 8 MB of a 16 MB part is data), and the demo image
won't approach that size (owner, 2026-11-27). The install input is the O1b2 lite result, 9.77 s per 1,556,480-byte
slot erase and 270 KB/s write-inclusive data throughput uncapped.
[Historical results](board-day1-results.md)

## Configuration and stand-ins

Build ID, signed image size, measured SPI clock, clip source and details,
container sizes, caps and duty are board pending. Planned configuration
uses CC35xx at 160 MHz, 4 MiB flash, 8 MiB PSRAM, ST7789 RGB565 and LVGL
9.6.0 with two 34-row partial draw buffers in DTCM (`dtcm8s`).

- D5 melody uses `AUDIO TONE` after Wi-Fi joins.
- D7 UI-started video uses `ASSET PLAY` (P2 stream).
- P1 preload is not built.
- D10 live flash writes under video await O1c. T1 and T2 download,
  authenticate and decrypt with the HSM. Install comes from the lite image.
