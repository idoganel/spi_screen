# CC35xx demo panel

From the repository root, start the panel with Python 3.14, PySide6 6.11
and pyserial. The window opens maximized. Close any serial terminal using COM17 first.

```powershell
python -B tools/demo_gui.py
```

The header shows the board connection, Wi-Fi IP (or **Wi-Fi lost** and
**Wi-Fi connecting…**), and running version and slot when the firmware
reports them. Press **F11** to toggle full screen.

The window is laid out for 1280x720 and fills any larger window (1366x768,
1536x864, 1920x1080) by scaling text and stretching the cards and charts.
Below 1280x720 the dashboard scrolls instead of clipping. Opening
**Engineering** shrinks the dashboard a little to make room. The charts are
drawn by the panel itself (60 s window, y scale from zero, 30 fps sits on
the top grid line), so only PySide6 and pyserial are needed. Text uses
Segoe UI.

Under the **Highlights** strip the dashboard has two rows of cards:

| Row | Cards | Role |
|---|---|---|
| 1, what the board is doing | **Display**, **Display link**, **Chip** | Picture, the SPI link to the panel, CPU |
| 2, what the presenter operates | **Firmware update**, **Fan**, **Network** | Update controls, fan control, Wi-Fi |

Row 1 splits the width roughly 42/24/34 so the Display card can hold its two
columns; row 2 is 38/24/38.

The Firmware update card is a third of the width: the picker, **Verify** and
**Install** share the first row, **Send tampered file** and the trial buttons
(**Reboot**, **Accept**, **Rollback**) the second, then the step strip, the
progress bar and the verdict. The Fan card shows the RPM beside its caption,
a small chart, the **Off/Low/Med/High** presets and the slider.

Use **Engineering** to see the console, per-task CPU table, the raw fan
readings, build info and last update result. The console hides stream rows
by default. **Show stream** displays up to one `SYS t=` row per second.
`SYS TASKS` and `SYS TASKNAMES` feed the dashboard without appearing in the
console. **Copy log** copies the text visible in the console. The panel uses the
saved credentials file for Wi-Fi and masks the password in the console.

## Settings

The first launch creates `build/demo_gui.json`. Edit it through **Settings**
before sharing the screen, or point the launcher at another JSON file with
`--settings PATH`. Relative asset, update and credential paths are resolved
from the repository root.

| Setting | Default |
|---|---|
| Port | COM17 |
| Console baud (`baud`) | 4,000,000, or `CC35_BAUD` if set and the settings file omits `baud` |
| Credentials file | `build/wifi-tira.json`, using the [Wi-Fi tool format](wifi.md) |
| Asset pack | `build/demo-real-av.bin`, containing `v_real` and `v_real_audio` |
| RAM clip (`clip`) | `v_real` |
| Flash clip (`flash_clip`) | `v_new` |
| Clip source (`source`) | `psram` (RAM). The **Clip from** selector also saves `flash` when you choose Flash |
| Minimum loops | 6. Long updates can extend playback |
| Update | **update 0.2** from `build/o1b2-2.siv` |
| Tampered update | **tampered** from `build/o1b2-3-bad.siv`, flagged tampered |
| Rate cap | 250 decimal KB/s. Use 0 for uncapped |
| CSV log folder (`log_dir`) | `build/logs`. Where **Record** saves its files |

The panel logs the responding rate and retries once at 115200 for legacy images.
Put the files in place before connecting. Use the product image with
`CC35_SIV_OTA=1`, FS1 and DEMO1 for both highlights and live fan controls.
The update list shows each file's version, read from its SIV container
header (for example **update 0.2 · 0.2.0.0**); a file that is not there
yet shows its name only.

## What the running image can do

The firmware says it in `BENCH INFO` (`ota=verify|install`, `flash_mb=`, O1c).
The panel shows it as a chip next to the **Firmware update** title, with
the running version and slot ("Running 0.3.0.0 · slot A"):

| Image | Chip | Buttons | Step strip |
|---|---|---|---|
| `ota=install` (product on the 16 MB flash, or the lite image) | **Install enabled** · 16 MB flash | Verify, Install, Send tampered file, Reboot, Accept, Rollback | Download, Authenticate, Write, Reboot, Trial, Accepted |
| `ota=verify` (product on the 4 MB flash) | **Verify only** · 4 MB flash | Verify, Send tampered file | Download, Authenticate |
| no `ota=` field (older firmware) | by detection: **Install enabled** if `GET /ota/status` reports a running slot (lite), otherwise **Verify only** | as above | as above |

Install, trial, accept and rollback are the same on the lite and the
product image: the panel reconnects over UART across the reboots, rejoins
Wi-Fi, shows the trial version and slot and asks for accept or rollback.

## Controls

The **Clip from: RAM / Flash** buttons sit next to the highlights. The
selected source applies to both highlights and the plain **Video** button.
To use the owner's built-in clip with sound, choose **Flash** on a 16 MB
image built with `v_new` and `v_new_audio` (see [build commands](assets.md#16-mb-built-in-clip)).
For **Video + audio + update**, select a suitable first untampered update
in Settings, such as `build/mb16/update-0.6.0.0.siv` when running `0.5.0.0`.

| Control | Board commands |
|---|---|
| Connect automatically | `BENCH INFO` (`SYS VERSION` on lite), `WIFI STATUS`, and if needed `WIFI LEAVE` and `WIFI JOIN` via the Wi-Fi helper. Reads `GET /ota/status` when Wi-Fi comes up |
| **Reconnect** (Network card) | `WIFI LEAVE`, then `WIFI JOIN` with the saved profile. With several profiles in the credentials file a chooser appears next to it and the chosen one is tried first |
| **RAM** source | Before playback, try `ASSET SRC psram`, then `ASSET LIST`. If selection is rejected or the pack lacks the required entries, send `POST /pack`, `ASSET SRC psram` and `ASSET LIST`. A valid uploaded pack can be selected again after playing from Flash |
| **Flash** source | Before playback, send `ASSET SRC flash` and `ASSET LIST` (`src=builtin`). Use `flash_clip` and report a missing clip or missing audio for the A/V highlight. Flash never sends `POST /pack`. The status and result identify Flash playback |
| **Video + audio + update** | Select and check the source as above, then send `SYS RESET`, the current `SYS LOG` mode, `LV PAUSE` and `ASSET PLAY <clip> <loops>`. Start `POST /ota/verify` about one second after the first observed video frames. Send `LV RESUME` when play ends |
| **Video + update** | Same sequence with `ASSET PLAY <clip> <loops> noaudio`. Firmware that rejects silent playback causes the button to be disabled for that connection |
| **Stop** | Cancels the active SIV request and calls `POST /asset/stop` (PS1). The play ends within about a second, the result line says `interrupted=1`, and the panel sends `LV RESUME`. If the route answers 404 (older firmware), the status line says "Stopping after this loop…" and playback finishes at its scheduled end. Works for both highlights and the plain **Video** button |
| **Fan screen** | `LV RESUME`, `LV SCENE fan`, `LV DEMO live` |
| **Video** | Selects and checks the source, then sends `SYS RESET`, the current `SYS LOG` mode, `LV PAUSE`, `ASSET PLAY <clip> 1` and `LV RESUME` |
| **LVGL demo** | `LV SCENE <name>`. The list comes from `lvgl_demos=` in `BENCH INFO` |
| **Off / Low / Med / High** or slider | `FAN <pct>`. Presets are 0/33/66/100. Drag updates go out at most four times a second, with a final value on release |
| **Verify** / **Send tampered file** | `POST /ota/verify?rate=<cap>` for the selected file or a configured tampered file |
| **Install** / **Reboot** | `POST /ota/install?rate=<cap>` stages the image. **Reboot** sends `POST /ota/reboot` to start its trial |
| **Accept** / **Rollback** | `POST /ota/accept` or `POST /ota/reject`, followed by `POST /ota/reboot`. The panel reconnects over UART, rejoins Wi-Fi if needed and checks the running slot |

## Live dashboard

The panel requests `SYS LOG 500 tasks` on connect and `SYS LOG 250 tasks`
while recording. The console pane reports the chosen mode once per connection.
The stream keeps updating the Display, Chip and Fan cards during playback,
when the board's command console is busy.

| Card | Source and readings |
|---|---|
| **Display** | Two columns. On the left the frame-rate number sits over the 60 s chart. On the right two stacked tiles carry the smoothness and audio answers, in large type so they read from across a room. **Frame timing**: the big reading is `p99 25.7 ms of 33.3` (`video_p99_us` against the 33.3 ms frame budget; the number turns amber above the budget), then `late N · dropped N` (interval `late` counts summed over the play, and video presentation gaps over 50 ms, amber above zero). **Audio**: the state word is **Playing 44.1 kHz stereo** in teal while `i2s_running` is set (format from the clip's audio entry in `ASSET LIST`), then `N underruns` for this play (red above zero) and `buffer min 3/4`, the fewest queued audio blocks out of the ring (`min_ring` and `BENCH INFO audio_ring`). Between plays both captions end in **· last play** and keep that play's figures; the audio state reads **Played 44.1 kHz stereo**, or **No audio** after a silent play (**Idle** before the first play). The buttons **Fan screen**, **Video** and **LVGL demo** sit under the columns. |
| **Display link** | The SPI link to the panel, from the raw `spi_bytes` and `spi_busy` counters on `SYS t=`. The big number is the throughput of the last interval in decimal MB/s, next to **of 5.0 MB/s** (`BENCH INFO spi_hz` divided by 8, 5.0 MB/s at 40 MHz). The bar under it is filled to throughput over that maximum, with **NN % busy** (the bus busy share of the same interval) beside it. A 60 s chart on the same scale follows. New SPI errors appear in red in the card header, counted for the current play, or for the connection outside a play. On firmware without the counters the card keeps its place, greyed out with **Not reported by this image**. |
| **Chip** | Total CPU and its chart use interval idle time from `SYS t=`. **Groups** shows the six CPU groups from `SYS TASKS`. **Threads** replaces the chart with one full-width list: friendly name, bar and right-aligned percent per thread, then **Other threads**. The number moves up beside the caption, with the idle share as **NN% free** next to it. It shows up to eight threads where the window is tall enough (1920x1080) and fewer at 1280x720 and 1366x768, where the hidden ones are added to **Other threads**; names are never shortened with an ellipsis. With **Engineering** open on a small screen the page scrolls and the list keeps four rows. Values update every sample. The order is ranked using a five-second smoothing time and can change at most once every five seconds. |
| **Fan** | `SYS t=` provides measured RPM and commanded duty. The dashed target line uses 4,900 RPM at 100% duty. The number and chart show the median of the last three readings. **Engineering → Fan raw** shows raw RPM, displayed RPM and duty. |

On firmware that rejects `tasks`, the panel uses the plain `SYS LOG`
stream and polls `SYS CPU` once a second and `FAN STATUS` four times a second.
During play, the two polls wait for the console. Total CPU and the Display
card still update from `SYS t=`. The group and thread bars hold their last
values, and the Fan card marks its reading as paused.

**Engineering → SYS CPU** shows the per-thread percentages sorted by load.
**Read SYS CPU** displays the board's cumulative report alongside them. The
button is disabled during playback.

| Board thread name | Chip label |
|---|---|
| `lcd_console` | Display + video |
| `lvgl` | UI (LVGL) |
| `audio` | Audio |
| `tcpip_thread`, `tcpip_threa` | TCP/IP |
| `http`, `http_accept` | HTTP |
| `cme` | Wi-Fi manager |
| `transport` | Wi-Fi transport |
| `eventThread` | Wi-Fi events |
| `wifi` | Wi-Fi |
| `sys_log` | Telemetry |
| `input` | Input |
| `Tmr_Svc` | Timers |

The tooltip gives the board name. Other names appear as the board prints them.

## Firmware update card

Firmware and RAM pack progress use the board's `http_bytes` since the
transfer began, capped at the file size. The displayed rate and ETA use
the board's latest receive interval. The Download step advances to
Authenticate when the count reaches the file size, and the result can
arrive between stream samples. On an older image without the counter,
the tooltip identifies PC send-queue progress.

The Firmware update card is as tall as the Display card at 1280x720: the
title row holds a compact capability pill, and the step strip is 45 px high.

After a verify or install, the facts under the verdict (one line of 14 px
text, wrapping to two on an install) show the file size,
the board's transfer time (`ms_total` when reported), average receive rate
(`kb_s`), and the sampled Wi-Fi + Update CPU average. They include dropped
frames when playback overlapped the transfer. Install results include
erase/start duration (`ms_start`, which includes the erase) and the longest
write call (`max_write_us`) when the board reports them. A line wraps only
between facts, never inside one. Example for a verify:
`4.77 MB · 21.0 s · 227 KB/s avg · 18% CPU · 0 dropped`.

## CSV session log (Record)

**Record** requests `SYS LOG 250 tasks` on the board worker. The button shows **Starting…** while
the worker waits up to 1.5 s for the task names. The worker then opens the file and writes the
metadata and `record_start` row. The button shows elapsed time as `mm:ss`. **Stop** saves the log
and restores `SYS LOG 500 tasks`. When playback holds the console, the file can close immediately and
the stream period is restored when the console becomes available. Closing the panel or saving
Settings also saves the open recording. The status line reports `Saved N rows…` and **Logs** opens
the folder.

The board supplies about four samples per second, including during `ASSET PLAY`. Each task’s
share is its run time divided by the board’s snapshot interval. The dashboard and CSV use that same
task reading. They also share the median of three fan readings from the stream. In polling fallback,
the panel requests plain `SYS LOG 250` and shows `This firmware has no per-task stream`.
The CSV records the stream at 4 Hz. Task CPU and fan cells are empty when the board supplies
no corresponding stream reading. Wi-Fi status is held with its age while the console is busy.

Task columns come from the initial name table and stay fixed for the file. The panel adds shares
that map to the same column. A task that appears later adds a `new_task:<name>` event and contributes
to its CPU group. A task missing from an interval has an empty cell. An empty cell always means the
reading or delta is unavailable. Zero is a valid result. Numbers use a decimal point on any locale.

The **interval** columns below cover adjacent `SYS t=` samples, except task CPU which uses the
interval reported by `SYS TASKS`. Fields marked **since reset** describe the board’s current
cumulative window after its last `SYS RESET` or boot. After a reset, a delta that cannot be
calculated stays empty.

The Update and Network cards and the CSV `xfer_*` fields follow the board's receive rate
for firmware updates and RAM packs. The host keeps a 32 KiB socket send buffer. Windows can
still queue the body before it reaches the board. `xfer_pc_sent_bytes` records that PC-side
count. On images without `http_bytes`, transfer columns use the PC-side reading.

| Columns in file order | Units and coverage |
|---|---|
| `wall_time`, `t_s`, `board_t_ms`, `interval_ms` | Local ISO 8601 with milliseconds, seconds since Record, milliseconds since the board’s last reset, and milliseconds in the stream interval |
| `playing`, `play_kind`, `source`, `event` | Playback flag (0/1), `video`, `highlight` or `highlight_noaudio`, asset source (`psram` or `flash`), and event markers |
| `fps`, `frames`, `video_frames`, `dropped`, `underruns`, `audio_running` | Interval FPS (video FPS during play), display and video frame counts, periods over 50 ms, and audio underruns. Audio state is 0/1 at the sample. |
| `dropped_total_board`, `underruns_total_board` | Counts of periods over 50 ms and audio underruns since reset |
| `cpu_total_pct`, `cpu_ui_pct`, `cpu_video_pct`, `cpu_wi_fi_pct`, `cpu_update_pct`, `cpu_idle_pct`, `cpu_other_pct`, `cpu_task_<name>_pct`, `cpu_window_ms`, `cpu_age_ms` | Interval percentages. Total comes from the board’s idle ticks and the stream interval. Groups and task columns use the task snapshot window in milliseconds, with the reading’s age in milliseconds. |
| `fan_rpm_raw`, `fan_rpm`, `fan_duty_pct`, `fan_age_ms` | Sampled RPM, displayed median RPM, commanded duty in percent, and reading age in milliseconds |
| `wifi_state`, `wifi_ssid`, `wifi_rssi_dbm`, `wifi_channel`, `wifi_link_uptime_ms`, `wifi_age_ms` | Held connection state, network name, RSSI in dBm, channel number, link uptime and reading age in milliseconds |
| `xfer_kind`, `xfer_sent_bytes`, `xfer_pc_sent_bytes`, `xfer_total_bytes`, `xfer_kb_s`, `xfer_last_kb_s`, `session_bytes` | Transfer kind (`pack`, `verify`, `install`), current bytes received by the board, bytes queued on the PC, file size, current and last reported transfer rates in decimal KB/s, and the session total received for panel uploads |
| `ota_mode`, `ota_running_slot`, `ota_trial`, `fw_version`, `ota_state` | OTA capability (`verify` or `install`), running slot, trial flag (0/1), firmware version, and panel OTA state |
| `board_late`, `board_dropped`, `board_missed`, `board_spi_errors`, `board_over33`, `board_periods`, `board_http_bytes`, `http_kb_s` | Interval counts of late video frames, dropped video frames, display refreshes over 16 ms, SPI errors, frame periods over 33,333 µs, measured frame periods, board HTTP bytes, and board HTTP rate in decimal KB/s |
| `spi_kb_s`, `spi_busy_pct` | Interval SPI throughput in decimal KB/s and bus busy time in percent. Both are empty on older firmware without the SPI counters or when the interval crosses a reset. |
| `spi_pct_since_reset`, `spi_bps_since_reset` | SPI busy time in percent and throughput in **bytes/s**, averaged since reset |
| `p50_us_since_reset`, `p95_ms_since_reset`, `p99_us_since_reset`, `max_us_since_reset` | Display frame-time percentiles and maximum since reset. The 95th percentile is in milliseconds and the others are in microseconds. |
| `video_p50_us_since_reset`, `video_p95_us_since_reset`, `video_p99_us_since_reset`, `video_max_us_since_reset` | Video frame-time percentiles and maximum since reset in microseconds |
| `decode_p50_us_since_reset`, `decode_p95_us_since_reset`, `decode_p99_us_since_reset`, `decode_max_us_since_reset` | Decoder-time percentiles and maximum since reset in microseconds |
| `min_ring_since_reset`, `gap_us_since_reset` | Minimum queued audio blocks and longest display refresh gap in microseconds since reset |
| `heap_min`, `telemetry_susp_us`, `telemetry_susp_max_us` | Minimum ever free RTOS heap in bytes, current snapshot’s scheduler suspension in microseconds, and peak suspension since the per-task stream was enabled |

The `event` cell joins multiple markers with `|`. Markers include `record_start`, `record_stop`,
`play_start`, `play_end`, `play_stopped`, `update_start`, `update_result:ok`,
`update_result:<reason>`, `reboot`, `wifi_lost`, `wifi_up`, `board_disconnected`,
`board_connected`, `counters_reset`, and `new_task:<name>`. The `counters_reset` marker indicates
either the board’s `SYS RESET` at the start of any play or an interval the panel discarded
when board counters went backwards. On disconnect, the file stays open and continues on reconnect.
A file write error ends recording and appears in the status line.

Files are named `session_<date>_<time>.csv` in the configured log folder, with UTF-8 BOM and CRLF.
Each recording gets a fresh file. Before the column header, the `# key=value` metadata begins
with `panel`, `started`, `firmware`, `bench_info`, `clip`, `update_file` (name only), then
`rate_cap_kb_s`, `sample_rate_hz`, `baud`. Excel shows the metadata as ordinary rows.
Use `pd.read_csv(path, comment='#')` with pandas.

Run the replay, recorder, and Qt offscreen tests from the repository root.

```powershell
cd tests
py -3.14 -m unittest test_demo_gui test_demo_gui_offscreen test_demo_gui_recorder
```

## Network card

| Field | Source |
|---|---|
| State pill: **Connected**, **Connecting…**, **Lost**, **Offline** | `WIFI STATUS`, a `WIFI LOST` notice, and the panel's own join attempts. **Lost** also turns the header Wi-Fi pill red and disables everything that needs the network until the board rejoins (the panel rejoins by itself, or use **Reconnect**) |
| Network | The saved profile's name from the credentials file (the password is never read into the display or logged). With a board that was already joined and several profiles, it shows the first |
| IP address, signal bars and dBm, channel, link up-time | `WIFI STATUS`, polled every 2 s while the console is free. While a play holds the console the last values stay on screen and the up-time keeps counting |
| Board receive rate | Decimal KB/s from the board's `http_bytes` change over each stream interval. The chart continues to show actual traffic between transfers, usually 0. **Last transfer** gives the board's result rate. Legacy images use PC-side progress during transfers and identify it in the tooltip. |
| Received | Session total for pack and update bytes from their progress, with the PC-side fallback on legacy images |

## Five-minute demo

1. **0:00–0:30** — Show the connected indicators and board display side
   by side. Start **Video + audio + update**. The first run may show pack
   loading before the clip starts.
2. **0:30–1:30** — Follow the frame timing, audio buffer, CPU and board receive rate.
   Let playback finish to show the summary and transfer facts.
   On a clean replay the summary is **150 KB/s · 30.0 fps · 0 dropped · audio OK**.
3. **1:30–2:30** — Run **Video + update**. Compare the CPU chart and show
   **audio off** in the second summary.
4. **2:30–3:30** — Click **Fan screen**, select **Med**, and watch the RPM
   approach its target. Return to **Off**. Show an LVGL demo if the menu
   is available.
5. **3:30–5:00** — Click **Verify**, then **Send tampered file**. Show
   **Authentication passed** followed by the red **Rejected:
   authentication failed (tag)** verdict. On an image that shows
   **Install enabled** (the product on the 16 MB flash, or the lite image),
   click **Install**, **Reboot**, wait for **Trial**, then **Accept** or
   **Rollback**. Check the slot and version after reconnecting.

## Replay

```powershell
python -B tools/demo_gui.py --replay tests/fixtures/demo_gui/showcase.log
```

Replay supplies synthetic UART records, asset pack progress and OTA
results. The simulated PC queues the whole upload immediately while the
board counter grows on the transcript's transfer schedule. Its task stream uses the task names and typical shares of the real board
(`lcd_console` about 2% idle and 30% during video, `lvgl` about 18% idle, `audio`, `tcpip_threa`,
`http`, `cme`, `transport`, `eventThread`, `wifi`, `sys_log`, `input`, `Tmr_Svc`, `IDLE`). Both clip sources, both highlights, standalone verification and tamper rejection
are available without the board or demo files. The automated replay tests
also exercise the lite and the product (`ota=install`) installation and
reboot state sequences, `WIFI LOST` and reconnect, and Stop through the
route and through the 404 fallback.
The sample uses `> COMMAND` headers and optional `seconds|record` prefixes
for timed replies. Its `HTTP` sections contain byte counts and result JSON.
The offscreen test exercises both buttons and the dashboard layout
(verify-only, lite and product install, at four window sizes, with both Display
tiles and the install facts line filled) through Qt. CTest reports it as skipped if its Python cannot import PySide6.
