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
minima are board pending. The pass criteria are 30 FPS and zero frame
periods above 33,333 µs for the display scenarios with video or OTA, zero
audio underruns in T2, fan RPM within 2% through OTA in T1 and T2,
verified and uninterrupted transfers, and peak CPU below 80%.

## Fan curve and calibration

| Item | Result |
|---|---|
| RPM min/avg/max at 0, 10, …, 100% duty | board pending |
| Capture RPM / pad RPM at 50% and 100% | board pending |
| Settled no-load median RPM at benchmark duty | board pending |

The setpoint uses a 4 s window at the benchmark duty after 4 s settling,
with LVGL paused, audio stopped and Wi-Fi joined but idle.

## OTA size sweep

| Payload | Verify at 250 KB/s | Verify uncapped |
|---|---|---|
| 0.3 MB | board pending | board pending |
| 0.7 MB | board pending | board pending |
| 1.3 MB | board pending | board pending |
| Full product, about 1.75 MB | board pending | board pending |

| Payload | Extrapolated verify | Extrapolated erase and install |
|---|---|---|
| 6.7 MB | board pending | board pending |
| 11 MB | board pending | board pending |
| 12 MB | board pending | board pending |

The model fits elapsed time by size and cap, holds Wi-Fi and phase rates
constant, and scales erase time by slot size. It assumes a 16 MB layout.
The 11 and 12 MB rows need a layout larger than the proposed 6.7 MB A/B
slots. The install input is the O1b2 lite result, 9.77 s per 1,556,480-byte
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
