I read the GUI code (`window.py`, `workers.py`, `protocol.py`) and the firmware that answers it (`sys_stats.c`, `ota_verify.c`, `lvport.c`, `audio_i2s.c`). I also checked a real journal from today's board run. I haven't run the GUI or the board myself.

## How it fits together

The panel sees the board through three channels:

1. **UART console at 4 Mbaud.** It carries commands such as `ASSET PLAY` and `LV PAUSE`, plus the `SYS t=` telemetry stream every 500 ms, or every 250 ms while recording.
2. **HTTP over Wi-Fi.** `POST /ota/verify` and `/ota/install` send the update file, and `/ota/accept|reject|reboot`, `/pack` and `/asset/stop` control the board. Routes are in [asset_http.c:56-88](assets/asset_http.c#L56-L88).
3. **The board's own counters.** Nearly every graph is a delta between two consecutive `SYS t=` rows, not a live measurement.

## What each graph shows, and what it doesn't

| Graph or tile | What it is | What it can't tell you |
|---|---|---|
| **Frame rate** | During a play, video frames per second. Otherwise, LVGL refreshes per second. Source: [Sample.fps](tools/demo_gui/protocol.py#L149). | A freeze appears only as a drop to 0 fps. It shows no duration. |
| **Frame timing** (`p99 25.7 ms of 33.3`) | The board's `video_p99_us`. It is built from the per-frame work time passed to `sys_stats_video`: decode plus send. | It is **not** the interval between frames. A stall that blocks the whole frame loop doesn't show up in it. |
| **late / dropped** | `late` is frames that finished after their deadline. **"Dropped" is really gaps over 50 ms** (`over50`), not the board's own `dropped` counter (which counts frames skipped to follow the audio clock, and the panel never shows it). Checked in [protocol.py:114](../../tools/demo_gui/protocol.py#L114). | A 17 s freeze counts as 1 dropped, the same as a 60 ms hiccup. |
| **Audio tile** | `i2s_running`, `underruns` and `min_ring` (the lowest ring-buffer fill). | It says nothing about audio quality, only buffer starvation. |
| **Display link** | `spi_bytes` delta over the interval, against 5.0 MB/s (40 MHz ÷ 8). "% busy" is the fraction of time a DMA pixel job was in flight. | Busy % is time on the wire. It is not efficiency. |
| **Chip → CPU** | 100 − idle%, from idle ticks in that interval. | It's an average over the sample, so short bursts blur. |
| **Chip → Groups / Threads** | Per-task run time, mapped to groups by thread-name prefix. Threads are ranked over 5 s. | See the "Update = 0%" trap below. |
| **Board receive rate** | Bytes the board's `lwip_recv` actually read, from the `http_bytes` counter. | It counts bytes at the receive call, not on air, and it includes pack uploads. |
| **Fan** | `fan_rpm` and `fan_duty` from the stream (median of 3). | The dashed target line assumes 4,900 RPM at 100%. |

All charts are 60 s rolling windows and auto-scale to at least their minimum.

## What each button does on the CC35

| Button | Panel sends | Board does |
|---|---|---|
| **Video** | `ASSET SRC`, `SYS RESET`, `LV PAUSE`, `TRACE RESET/ON`, `ASSET PLAY clip 1`, then `LV RESUME` and `TRACE DUMP`. | `LV PAUSE` drains LVGL and **releases its draw buffers** ([lvport.c:371](platform/cc35xx/lvport.c#L371)), so the video player owns the panel. `SYS RESET` zeroes all counters. |
| **Video + audio + update** | The same sequence with N loops. About 1 s after the first frame it starts `POST /ota/verify?rate=250`. | **A verify only.** It never writes flash. The loop count is raised so the clip outlasts the transfer ([workers.py:1012-1016](tools/demo_gui/workers.py#L1012-L1016)). |
| **Video + update** | Same, with `noaudio`. | Same, with no I2S. |
| **Stop** | Cancels the HTTP request and calls `POST /asset/stop`. | The play ends at the next frame with an audio fade. The panel then sends `LV RESUME`. |
| **Clip from RAM / Flash** | Nothing until you play. Then `ASSET SRC psram` or `flash`. | RAM is the uploaded pack in PSRAM. Flash is the built-in pack read from main flash. If RAM has no pack, the panel auto-uploads one with `POST /pack`. |
| **Fan screen / LVGL demo** | `LV RESUME`, `LV SCENE fan`, `LV DEMO live`, or `LV SCENE <name>`. | Switches what LVGL draws. |
| **Verify** | `POST /ota/verify?rate=<cap>`. | See the OTA walkthrough below. |
| **Send tampered file** | The same route with the flagged file. I didn't read the handler. | Expected result: `reason:"tag"`, shown as "Rejected: authentication failed". |
| **Install** | `POST /ota/install`. | See below. It is disabled for a tampered file, in a trial, or when a reboot is staged. |
| **Reboot** | `POST /ota/reboot` | Returns 202, waits 250 ms, then `psa_fwu_request_reboot`. The image boots in trial. |
| **Accept / Rollback** | `POST /ota/accept` or `/ota/reject`, then `/ota/reboot`. | Calls `psa_fwu_accept` or `psa_fwu_reject`, then reboots. The panel reconnects and checks the slot. |
| **Record / Stop** | `SYS LOG 250 tasks`, plus `TRACE` around each play. | Writes `journal.jsonl`, then builds the xlsx and HTML report. |

## The OTA, flash and video questions

**Verify.** [ota_verify_http](platform/cc35xx/ota/ota_verify.c#L215) reads 4 KiB chunks. A board-side token bucket enforces the 250 KB/s cap. Each chunk is authenticated through the hardware security module (HSM) using AES-SIV. Nothing is written in verify mode. In today's journal, 1.78 MB took 7.66 s: 3.4 s receiving and 3.9 s in crypto, at 231 KB/s. Crypto time is about as large as receive time at this cap, so the cap doesn't cost any wall-clock time.

**Install.** The same path, with the firmware-update (FWU) writer attached. Before the first byte it erases the inactive slot, and `ms_start` includes that erase. The audio task is paused for the erase ([siv_app_flash_pause](platform/cc35xx/ota/ota_verify.c#L79)) because `CC35_ERASE_AUDIO` defaults to 0. Each sector erase masks interrupts for 26–46 ms. On 2026-12-04 the full-slot erase froze the picture for **17 s** ([GAP1.md](docs/tasks/GAP1.md)). Pre-erasing the slot before the video moves that freeze out of the clip ([benchmark-experiments.md:769](docs/benchmark-experiments.md#L769)).

**Trial, accept, rollback.** Install stages the image and then reboots into trial. Accept and reject are guarded. The guards are same-major version and rollback-off, per the ROADMAP SIV2 row.

**Video.** Its numbers on today's run: 900 frames, 0 late, 0 dropped, 0 underruns, gap p50 33.3 ms, and 54% idle. That is a clean pass while a verify runs.

## Traps to know before they question you

- **The highlight buttons verify, they don't install.** Nothing in the GUI installs during video. That test is the separate `install_av.py` bench script.
- **"Update" CPU is probably always 0% on the product.** The "Update" group matches tasks named `siv` or `ota`, and the product has neither. The crypto runs in the `http` thread, which lands in the "Wi-Fi" group. That is why the facts line sums Wi-Fi and Update. This is inferred from the task names and where `ota_verify_http` runs, so check it on the board.
- **The live GUI can't show how long a freeze lasted.** It shows a drop to 0 fps and one "dropped". The length (`vgap_max_us`, `erase_ms`) appears only in the recorded report.
- **Settings drift:** `docs/demo-gui.md` defaults to COM17, `wifi-tira.json` and update 0.2. Your saved `build/demo_gui.json` uses COM11, `wifi-hotspot.json` and 0.8.0.1.

## Not verified

I haven't read `stop_clicked`, `send_tampered`, `record_clicked` or the `Recorder` and `report_*` code in detail. I also haven't run the offscreen or replay tests. I didn't confirm that the board's `dropped` counter is always 0. I can do any of these next.

I'd suggest running the replay (`python -B tools/demo_gui.py --replay tests/fixtures/demo_gui/showcase.log`) and pressing every button. It's the quickest way to rehearse the Q&A without the board.