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

The Firmware update card is a third of the width: the picker, **Verify**,
**Pre-erase** (16 MB product only) and **Install** share the first row, **Send tampered file** and the trial buttons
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
| Session folder (`log_dir`) | `build/logs`. Where **Record** saves its sessions |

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
| **Stop** | Cancels a highlight's verification. During a **Loop** install, waits for the write to finish even if it fails. The panel retries `POST /asset/stop` after busy replies, timeouts or `playing=0` until the board reports `playing=1` or playback ends. After three misses it shows **Still retrying Stop…**. A 404 on **Video** or either highlight means older firmware without Stop, so **Stopping after this loop…** appears and the play runs to its scheduled end. **Loop** retries a 404 too. An interrupted play reports `interrupted=1`, followed by `LV RESUME` |
| **Fan screen** | `LV RESUME`, `LV SCENE fan`, `LV DEMO live` |
| **Video** | Selects and checks the source, then sends `SYS RESET`, the current `SYS LOG` mode, `LV PAUSE`, `ASSET PLAY <clip> 1` and `LV RESUME` |
| **Loop** | Repeats the selected clip up to 1000 times (`ASSET PLAY <clip> 1000`). A successful **Install** or **Stop** ends playback early. Requires Wi-Fi and a successful `POST /asset/stop` probe before playback |
| **LVGL demo** | `LV SCENE <name>`. The list comes from `lvgl_demos=` in `BENCH INFO` |
| **Off / Low / Med / High** or slider | `FAN <pct>`. Presets are 0/33/66/100. Drag updates go out at most four times a second, with a final value on release. The board takes fan commands only between plays, so presets and slider are disabled during **Video**, **Loop** and both highlights. Streamed RPM and duty keep updating |
| **Verify** / **Send tampered file** | `POST /ota/verify?rate=<cap>` for the selected file or a configured tampered file |
| **Pre-erase** | `POST /ota/erase`: erases the inactive slot now (about 17 s on the W25Q12PW), so the **Install** that follows starts writing at once ([chip-limits #14](chip-limits.md#14-whole-slot-erase-stops-the-video-for-17-s-o1c)). Audio is paused for the erase. The LVGL screen keeps updating between sectors, but slowly ([why](demo-qa.md#5-what-is-pre-erase-and-why-does-the-screen-keep-updating-during-it)). Run it before starting a clip. Refused (HTTP 409) during a trial (the inactive slot is the rollback image), with a staged image, or while a transfer or pack upload runs. An already erased slot answers at once |
| **Install** / **Reboot** | `POST /ota/install?rate=<cap>` stages the image. During **Loop**, the verdict and facts appear as soon as the install finishes. A failure shows the reason and lets you retry **Install** in the same loop. A staged image ends the loop automatically. After `LV RESUME` the panel checks `GET /ota/status` once. **Reboot** becomes available when the panel is idle and the board confirms a pending reboot. It sends `POST /ota/reboot` to start the trial |
| **Accept** / **Rollback** | `POST /ota/accept` or `POST /ota/reject`, followed by `POST /ota/reboot`. The panel reconnects over UART, rejoins Wi-Fi if needed and checks the running slot |

## Live dashboard

The panel requests `SYS LOG 500 tasks` on connect and `SYS LOG 250 tasks`
while recording. The console pane reports the chosen mode once per connection.
The stream keeps updating the Display, Chip and Fan cards during playback,
when the board's command console is busy.

| Card | Source and readings |
|---|---|
| **Display** | Two columns. On the left the frame-rate number sits over the 60 s chart. On the right two stacked tiles carry the smoothness and audio answers, in large type so they read from across a room. **Frame timing**: the big reading is `p99 25.7 ms of 33.3` (`video_p99_us` against the 33.3 ms frame budget; the number turns amber above the budget), then `late N · dropped N` (interval `late` counts summed over the play, and video presentation gaps over 50 ms, amber above zero). Once the first frame arrives, a picture held for at least 100 ms shows **STILL 7.2 s** in amber, counting from the last frame (`video_age_ms`). When motion resumes, **longest still 7.5 s** shows the largest observed hold or completed gap (`vgap_max_us`) of at least 100 ms in this play. **Audio**: the state word is **Playing 44.1 kHz stereo** in teal while `i2s_running` is set (format from the clip's audio entry in `ASSET LIST`), then `N underruns` for this play (red above zero) and `buffer min 3/4`, the fewest queued audio blocks out of the ring (`min_ring` and `BENCH INFO audio_ring`). Between plays both captions end in **· last play** and keep that play's figures; the audio state reads **Played 44.1 kHz stereo**, or **No audio** after a silent play (**Idle** before the first play). The buttons **Fan screen**, **Video**, **Loop** and **LVGL demo** sit under the columns. |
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

## Session recording

**Record** opens a fresh `session_<date>_<time>/` under **Session folder** (`log_dir`).
The panel requests `SYS LOG 250 tasks` and appends telemetry, task snapshots, held readings,
events, board results, session facts and decoded trace records to `journal.jsonl`. Each JSON
line is flushed as it arrives. The journal keeps the board's original counters and result
fields so later reports can use them. It excludes Wi-Fi network names and credentials.

**Stop** closes the journal and displays **Building report…** while a worker writes
`session.xlsx` and `report.html`. The board returns to `SYS LOG 500 tasks` when its console is
free. In polling fallback the panel requests the same periods without `tasks`. Closing
the panel or saving Settings also saves an open session. **Logs** opens the configured
folder. **Report** opens the last saved HTML report in the default browser.

Run the rebuild command from the repository root. Installations with `xlsxwriter` write
the workbook. If Excel is holding it open or the library is unavailable, the HTML and
journal remain available and the panel shows the rebuild command.

```powershell
py -3.14 -m tools.demo_gui.report "build/logs/session_<date>_<time>"
```

### Workbook

All sheets have a frozen header and filter. Numbers are numeric cells, an empty cell
means the measurement is unavailable, and KB/s uses decimal kilobytes. Times labelled
`time_s` are seconds from Record. Clock values use local ISO 8601.

| Sheet | Columns and units |
|---|---|
| Summary | Session start (s), local start, kind, play number, clip, source, duration (s), frames (count), FPS, frame-gap p50/p99/worst (ms), still picture (s, sum of gaps over 100 ms), gaps over 50/100 ms (counts), late/dropped/underruns (counts), average board CPU (%). Update rows also give file name and size (bytes), result, slot preparation/erase and longest write (ms), stalls (count), data rate (KB/s), and Wi-Fi plus Update CPU (%). Header comments identify values calculated by the panel. |
| Phases | Play number, phase, start and end (s from play start), duration (s), FPS, gap p50/p99/worst (ms), still picture (s), late frames and underruns (counts), board receive rate (KB/s) and average board CPU (%). |
| Charts | Native charts for interval fps and worst gap (ms), per-play frame-gap scatter (ms vs s), stacked CPU by group (%), and board receive rate (KB/s). The time charts use phase codes on a secondary axis. The sheet lists the codes and their phase names. CPU uses stream samples as its categories. |
| Timeline | Session time (s), clock, phase and code, fps, frames (count), maximum completed gap (ms), gaps over 50 ms, late, dropped and underruns (counts), audio on (0/1), total and grouped CPU (%), board receive and SPI (KB/s), SPI busy (%), fan RPM and duty (%), Wi-Fi RSSI (dBm), minimum heap (bytes), OTA state, erase time accrued (ms) and age of last video frame (ms), then the display task's own state from `LV STATS`: scene name (`fan`, `assets`, an LVGL demo), fan demo profile (`live`, `sweep`, …), frames per second and busy (%) of its last window, and the age (ms) of that reading. The `LV STATS` reading is polled every 3 s while recording (`UI_POLL_SECONDS`) and just before each play, verify, install or screen command; it is held between readings, so use `ui_age_ms` to see how fresh it is, and it is empty in sessions recorded before this column existed. Deltas cover a single stream interval. |
| Frames | Play number, play-relative and session times (s), frame gap (ms), late and capped flags (0/1), phase. The first frame has an empty gap. |
| Events | Session time (s), clock, one event name and detail, play and update numbers, and the board's result fields in their original units when reported. `panel_action` events record what the user pressed (`highlight`, `video`, `verify`, `install`, `fan_screen`, `scene`, or `raw <first word>`); raw console commands are journaled by their first word only, so credentials never reach the log. |
| Tasks | One row per task snapshot, with session time (s), clock, snapshot window (ms), and a CPU share (%) column for every task name received from the board, including tasks first seen later in the session. |
| Session | Panel version, local start and stop, firmware version and slot, BENCH INFO, clip, update file name, rate cap (KB/s), stream period (ms), baud (bits/s), board time base and advertised telemetry capabilities when known. |

### HTML report and trace

`report.html` is a standalone printable summary with the session facts, the Summary and
Phases tables, a sentence per play, and inline charts. Shaded bands show the phases on
the session time axes. The per-frame charts use seconds from play start.

On firmware that advertises `trace=1`, a recorded play resets and enables the trace
before `ASSET PLAY` and collects the dump after playback returns. The panel anchors the
first `frame_done` RTC timestamp to the host's play command. **Trace and session times
align to about ±0.25 s.** Stop after a play finishes to capture its result and trace.
A stop during playback preserves the journal through that point and may omit that play's
result or trace. A play that exhausts the board's trace buffer loses its earliest trace
records, which can also shift the phase alignment.

A play without a transfer has one `play` phase. Otherwise the report uses
`before_transfer`, `erase` when present, `write` for installs or `transfer` for verifies,
and `after_transfer`. Trace erase markers define the erase when available. On older
traces, when `ms_start` exceeds one second, the longest HTTP-read gap estimates its bounds.
Legacy trace values correct the known loop-boundary timestamp jitter, and a gap longer
than 0.5 s uses RTC timestamps to recover the full hold. When a long frame gap spans the
erase, its still-picture time is credited to that phase. Frame rate counts completed
frames within each phase.

On firmware without GAP1, the new interval readings are blank and still-picture time
comes from the trace if available. Without a trace, transfer bounds use the host events,
the Frames sheet explains why it has no data, and the per-frame charts are omitted.
The Tasks sheet explains when no per-task snapshots are available.

The `full1` and `pre1` fixtures keep all traced frames and the HTTP read boundaries from
the board's 2026-12-04 runs. They use one in four stream samples and the documentation IP
`192.0.2.10`.

From the repository root, run the replay and report tests with

```powershell
cd tests
py -3.14 -m unittest test_demo_gui test_demo_gui_recorder test_demo_gui_report
py -3.14 test_demo_gui_offscreen.py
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
