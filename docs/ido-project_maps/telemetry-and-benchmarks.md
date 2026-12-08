# Reading the dashboard and bench results

For playback, answer three questions separately. How long did the player spend preparing and sending a frame? How long did the panel hold the previous picture? Did the audio clock make the player skip a source frame? The firmware records a different measurement for each. A smooth-looking average frame rate can coexist with a long hold, so start with frame periods when looking for visible interruptions. [Firmware statistics](../../platform/cc35xx/sys_stats.c) · [Frame scheduling](audio-and-frame-pacing.md)

## From firmware events to the report

| Source | What it records | What it can answer |
|---|---|---|
| UART `SYS t=…` | A timed snapshot of board counters and status. The panel normally requests 500 ms intervals, or 250 ms while recording. `sys_log` can emit it while the console task plays the clip. | How busy was this interval? How many frames completed? Was there a long gap? |
| UART `SYS TASKNAMES` and `SYS TASKS` | The board's task IDs and names, then per-task run-time deltas for each requested `tasks` interval. | Which task used CPU during the sample? |
| Final `ASSET AV` or `ASSET PLAY` line | Totals and timing summaries for a play. `ASSET AV` includes frames skipped by the audio clock and audio underruns. | How many frames finished late or were skipped? What was the worst completed gap over the whole play? |
| HTTP update reply | Result and wall-clock timing for an OTA verify or install request, including slot preparation and write timings when applicable. | Did the request authenticate or stage? What portion was spent preparing the slot, receiving, authenticating or writing? |
| `TRACE DUMP` | A PSRAM ring of timestamped board events, including frame completions, HTTP reads, verify events, erase boundaries, audio underruns and LCD timeouts. | Which event lined up with the frame hold, and how long did it last? |

The live dashboard calculates most rates from the difference between two snapshots divided by the elapsed board time. For example, 15 video completions over 500 ms give 30 FPS. Board fields such as `video_p99_us` and `min_ring` already summarize a window and are read directly. A counter reset starts a fresh interval baseline, and missing samples can make subsequent intervals longer. When the image advertises `trace=1`, the trace can keep individual events in a 65,536-entry ring and send them in a dump after the play. A long trace can overwrite its oldest events. [Board snapshots and trace](../../platform/cc35xx/sys_stats.c) · [Delta calculations](../../tools/demo_gui/protocol.py) · [Recording behavior](../demo-gui.md#html-report-and-trace)

## What the live readings mean

| Live reading | Source and interpretation |
|---|---|
| **Frame rate** | `Δvideo_frames / Δtime` while the panel is playing, and `Δframes / Δtime` for LVGL at other times. A zero interval can mean a stable idle UI or a held video. Read it alongside the play state. |
| **Frame timing p99** | `video_p99_us` estimates the 99th percentile from the board histogram of per-frame work since `SYS RESET`. Work covers decode and display transfer through the last wait after a frame is chosen. Time spent between frames waiting for the next deadline is outside that histogram. The tile compares the value to a fixed 33.3 ms budget for the 30 FPS demo. |
| **Late** | Count of frames that crossed a presentation deadline. The audio-backed player checks the I2S sample position, and the silent player uses elapsed CPU time. |
| **Dropped** | The GUI uses the delta of `over50` for the live tile and the final play's `over50` for the highlight summary. Each gap longer than 50 ms counts once. A 51 ms gap and a 17 s gap add the same count. |
| **Audio** | `i2s_running` gives the running state, `underruns` counts gaps caused by starvation, and `min_ring` is the lowest measured fill in blocks. Ring depth comes from `BENCH INFO`. A healthy ring shows that scheduled data was available to I2S. |
| **Display link** | `Δspi_bytes / Δtime` gives decimal MB/s of successful pixel DMA payload. `Δspi_busy` gives the share of the sampling interval occupied by pixel DMA jobs, including a job already in flight at sampling time. The throughput bar's reference is `spi_hz / 8`, or 5.0 MB/s at 40 MHz. It and the busy percentage answer different questions. |
| **Board receive rate** | `Δhttp_bytes / Δtime` counts bytes returned to board HTTP handlers by the receive path, including asset pack and OTA body data. The sender's progress can lead board receive progress. |
| **CPU and fan** | Total CPU is `100% − interval idle share`. Task shares come from the separate task snapshots. The fan card shows measured RPM and commanded duty with a three-sample median RPM. Its dashed line uses the panel's 4,900 RPM full-duty reference. |

The firmware's actual `dropped` counter counts source frames skipped by the audio-master player as it catches up. The workbook has separate `dropped` and `gaps_over50` fields. `SYS t=` has a shared period counter that can also include consecutive LVGL refreshes. For an isolated play's `over50`, use the final play line, which is based on a per-play histogram of video periods. [Board producers](../../platform/cc35xx/sys_stats.c#L145-L180) · [Stream period accounting](../../platform/cc35xx/sys_stats.c#L301-L334) · [Live aggregation](../../tools/demo_gui/workers.py#L406-L442) · [Workbook column mapping](../../tools/demo_gui/session.py#L42-L62)

Task groups use name prefixes. The HTTP handler that processes the OTA request runs in `http`, included in **Wi-Fi**. **Update** covers tasks whose names start with `siv` or `ota`, so it can stay at zero while the HTTP task authenticates an update. The recorded Wi-Fi-plus-Update CPU metric combines both groups and includes other work by those tasks. [Task groups and names](../../tools/demo_gui/protocol.py#L271-L290) · [HTTP task creation](../../platform/cc35xx/web.c#L411-L430)

## How to measure a freeze

A **frame gap** is the wall time between two recorded frame presentations. For a frame that writes pixels, the board stamps completion after the final LCD wait. If every band is unchanged, the panel keeps the previous pixels and the player assigns a presentation stamp using the scheduled frame start and previous frame latency. This preserves the cadence of intentional identical frames. The board's frame trace uses the same stamp as its gap calculation. [AV presentation timestamps](../../platform/cc35xx/av_player.c#L219-L260) · [Frame stamp helper](../../common/sys_metrics.h)

During the default full-slot erase, firmware pauses the audio task and the audio-master video waits for its clock to advance. The ST7789 holds the last picture. Playing can resume with zero late frames, skipped frames and audio underruns because the media clock also paused. Look for the long completed gap and the erase interval on the wall clock. [Install and erase path](wifi-ota-and-flash.md) · [Board experiment](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04)

| Field or event | How to read it |
|---|---|
| `video_age_ms` | Time since the last video presentation during an active play, sampled when the logger gets CPU. Useful while a hold is in progress. It reads zero outside a play. |
| `vgap_max_us` | The largest completed video gap since the prior periodic `SYS LOG` sample. The periodic read clears the interval maximum. An on-demand `SYS STATS` read leaves it available. |
| `erase_ms` | The board's cumulative time in completed slot-preparation brackets since `SYS RESET`. The report Timeline shows the interval change in that counter. |
| `gap_us_max`, `held_ms` | The largest video gap in a play, and the sum of full gaps longer than 100 ms. A play with multiple holds can have `held_ms` larger than its single worst gap. |
| `erase_start` and `erase_end` | Board trace marks for when slot preparation began and ended. The full frame gap can extend a little beyond those marks. |

GAP1 switched frame periods to the RTC microsecond clock, which keeps advancing while flash erase masks interrupts. The older play line had reported 1.88 s for a hold that the RTC trace showed lasted about 17 s. The benchmark suspected an undercount from the SysTick fallback. Its board log omits the selected profiling clock, so the cause remains uncertain. Work and decode timings still use the profiling clock. The trace's packed 24-bit value caps at `0xFFFFFF` (about 16.78 s). The decoder can recover the full period by subtracting the RTC timestamps and marks the row as capped. [GAP1 timing changes](../tasks/GAP1.md#deliverables) · [Trace decoding](../../tools/bench_trace.py) · [GAP1 board result](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04)

## Where to look in a recording

1. **Open Summary or `report.html`** to find a play's worst frame gap, still-picture time and update result. These combine the final board results with trace or interval data when needed. A single p99 can miss a one-off freeze. Read worst gap and still-picture time alongside it.
2. **Open Phases** to compare `before_transfer`, `erase`, `write` or verify `transfer`, and `after_transfer`. The report uses trace erase markers where available. During a long hold it assigns the gap to the erase if most of the gap elapsed there, even though the next frame completes after the erase.
3. **Open Frames** for the exact recorded gaps and the phase of each frame. Use **Timeline** for coarser sample data such as `video_age_ms`, elapsed erase time, FPS, CPU and receive rate. Use **Tasks** for individual CPU shares and **Events** for the action and result fields.
4. **Open `journal.jsonl`** for the underlying event and telemetry records. For trace-derived rows, board-relative timing is available at microsecond resolution. The report aligns its first traced frame to the host play command, so cross-clock alignment is approximate (about ±0.25 s). Empty cells mean that the session lacked the measurement. Stopping recording during a play can leave the terminal result or trace unavailable.

[Workbook and HTML descriptions](../demo-gui.md#session-recording) · [Phase and result calculations](../../tools/demo_gui/analysis.py) · [Report column definitions](../../tools/demo_gui/report_tables.py)

## What the board runs established

| Experiment on board #2X | Measured result | Scope |
|---|---|---|
| **Baseline display and video**, M1, 40 MHz LCD, Wi-Fi unjoined | Full-screen `dtcm8s` LVGL measured 38.3 FPS with 89% SPI busy. The partial-update fan sweep measured 56.7 FPS with 16% SPI busy. The older `av_motion` A/V run averaged 29.7 video FPS with zero late or skipped frames. | Different workloads use different amounts of the wire and CPU. These are measurements of the M1 firmware and its specific scenes. [M1 hardware profile](../hardware-profile.md#cpu-and-frame-rate) |
| **Verify alongside real video**, VP1 A/B/A, real 4-bit clip, T1, 250 KB/s cap | Peak CPU fell from 99.3–99.6% with stock LZ4 to 77% with the custom decoder. Verify rose from 135–137 to 227 KB/s. Both arms logged zero late frames and 29–30 interval FPS. | Verify performs authentication with no slot write. This older run also had a known gap artifact from identical source frames, corrected later in VP1b. [VP1 A/B/A](../benchmark-experiments.md#vp1-aba-stock-vs-cc35_lz4_fast2-board-2x-2026-11-28) · [VP1b gap fix](../benchmark-experiments.md#vp1b-product-default-and-held-frames) |
| **Install during PSRAM A/V with a whole-slot erase**, 16 MB `0.5.0.3`, 4.75 MB update at 250 KB/s | Three runs held the picture for 17.0–17.1 s. Total install took 40.1–42.1 s. During writing, playback ran at 29.95–29.97 FPS. | The 17 s interruption was the erase phase on the tested W25Q12PW. Late, actual skipped frames and underruns were zero. [Install experiment](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04) |
| **Same install with the slot pre-erased**, 16 MB `0.5.0.3` | Three runs recorded 0 s of still picture, 29.98–29.99 FPS during writing and 24.8–33.5 s for the install. The erase took about 17 s before the video in this setup. | Moving slot preparation moved the interruption outside playback. These runs used a PSRAM clip. [Pre-erase comparison](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04) |
| **Repeat whole-slot hold with GAP1**, 16 MB `0.5.0.4` | `gap_us_max=17147314`, `held_ms=17147` and trace erase markers 17,097 ms apart. The RTC timestamps recovered the long frame gap and the interval stream agreed. | This run validated the timing fix on board. The picture still paused during the erase. [GAP1 board result](../benchmark-experiments.md#install-while-a-video-plays-erase-in-the-video-vs-pre-erased-slot-board-2x-2026-12-04) |

The checked-in [`full1`](../../tests/fixtures/demo_gui/full1/console.log) and [`pre1`](../../tests/fixtures/demo_gui/pre1/console.log) recording fixtures represent the older install test. They retain the frame trace and HTTP-read boundaries and sample the stream sparsely. They let the reporting code exercise erase and no-erase cases without a live board. [Fixture details](../demo-gui.md#html-report-and-trace) · [Report tests](../../tests/test_demo_gui_report.py)

[System overview](README.md) · [Demo panel controls](demo-panel.md) · [LVGL and display](lvgl-and-display.md)
