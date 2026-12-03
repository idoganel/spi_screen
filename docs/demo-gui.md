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

Use **Engineering** to see the console, per-task CPU table, the raw fan
readings, build info and last update result. **Copy log** copies the console
text. The panel uses the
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
| **Video + audio + update** | Select and check the source as above, then send `SYS RESET`, `SYS LOG 500`, `LV PAUSE` and `ASSET PLAY <clip> <loops>`. Start `POST /ota/verify` about one second after the first observed video frames. Send `LV RESUME` when play ends |
| **Video + update** | Same sequence with `ASSET PLAY <clip> <loops> noaudio`. Firmware that rejects silent playback causes the button to be disabled for that connection |
| **Stop** | Cancels the active SIV request and calls `POST /asset/stop` (PS1). The play ends within about a second, the result line says `interrupted=1`, and the panel sends `LV RESUME`. If the route answers 404 (older firmware), the status line says "Stopping after this loop…" and playback finishes at its scheduled end. Works for both highlights and the plain **Video** button |
| **Fan screen** | `LV RESUME`, `LV SCENE fan`, `LV DEMO live` |
| **Video** | Selects and checks the source, then sends `LV PAUSE`, `ASSET PLAY <clip> 1` and `LV RESUME` |
| **LVGL demo** | `LV SCENE <name>`. The list comes from `lvgl_demos=` in `BENCH INFO` |
| **Off / Low / Med / High** or slider | `FAN <pct>`. Presets are 0/33/66/100. Drag updates go out at most four times a second, with a final value on release |
| **Verify** / **Send tampered file** | `POST /ota/verify?rate=<cap>` for the selected file or a configured tampered file |
| **Install** / **Reboot** | `POST /ota/install?rate=<cap>` stages the image. **Reboot** sends `POST /ota/reboot` to start its trial |
| **Accept** / **Rollback** | `POST /ota/accept` or `POST /ota/reject`, followed by `POST /ota/reboot`. The panel reconnects over UART, rejoins Wi-Fi if needed and checks the running slot |

The Display and Chip cards use 500 ms telemetry. A dropped frame is a
video presentation gap over 50 ms. The Fan card uses `FAN STATUS` at 4 Hz
while the console is free. Its dashed line shows the target at 4,900 RPM
per 100%. The number and chart show the median of the last three readings,
so one bad tach sample cannot spike them; the raw readings are in
**Engineering**, tab **Fan raw**. Playback blocks console commands, so the
fan reading pauses and queued commands run when the console returns.

## CSV session log (Record)

**Record** in the top bar saves every dashboard value to a CSV file, for analysis after the demo
(GUI4). It needs the board connected; Wi-Fi is not required, so the Wi-Fi columns stay empty on a
UART-only board. Click it again to stop. The status line says `Saved N rows to session_….csv`, and
**Logs** opens the folder. Closing the window also saves.

- **Rate:** one row per board stream sample, 4 per second. While recording the panel runs
  `SYS LOG 250` (the firmware minimum) and reads `SYS CPU` 4 times a second. It returns to
  `SYS LOG 500` when recording stops.
- **Per interval, not running totals.** `dropped`, `underruns` and `fps` describe the 250 ms the
  row covers, so an idle stretch is zeros and does not dilute a later play. The board's own
  cumulative counters are in `dropped_total_board` and `underruns_total_board` for cross-checks.
- **Empty cell means no reading.** Zero is a real value for drops and underruns, so a missing value
  is never written as 0. Numbers use `.` as the decimal separator on any Windows locale.
- **Held readings carry an age.** Fan, Wi-Fi and per-task CPU arrive on their own schedule. A row
  repeats the last reading and `fan_age_ms`, `wifi_age_ms`, `cpu_age_ms` say how old it is.
- **During a play the console is busy** (`ASSET PLAY` blocks it), so per-task CPU, fan and Wi-Fi
  cannot be read: those cells are empty for the play rows. The first `SYS CPU` after the play is
  the board's average over the whole play, and `cpu_window_ms` says how long that window was.
  Per-task CPU at 4 Hz during playback needs a firmware change (per-task load on the stream line).
- **Events** are in the `event` column of the next row, joined with `|`: `record_start`,
  `record_stop`, `play_start`, `play_end`, `play_stopped`, `update_start`, `update_result:ok` or
  `update_result:<reason>`, `reboot`, `wifi_lost`, `wifi_up`, `board_disconnected`,
  `board_connected`, `counters_reset`, `new_task:<name>`.
- A board that disconnects mid-recording does not close the file. It logs `board_disconnected`
  and continues after the panel reconnects. A write error closes the file and says so.

Columns, in file order: `wall_time`, `t_s`, `board_t_ms`, `interval_ms`; `playing`, `play_kind`
(`video`, `highlight`, `highlight_noaudio`), `source`, `event`; `fps`, `frames`, `video_frames`,
`dropped`, `underruns`, `audio_running`; `dropped_total_board`, `underruns_total_board`;
`cpu_total_pct`, one `cpu_<group>_pct` per CPU group, one `cpu_task_<name>_pct` per board task,
`cpu_window_ms`, `cpu_age_ms`; `fan_rpm_raw`, `fan_rpm`, `fan_duty_pct`, `fan_age_ms`;
`wifi_state`, `wifi_ssid`, `wifi_rssi_dbm`, `wifi_channel`, `wifi_link_uptime_ms`, `wifi_age_ms`;
`xfer_kind`, `xfer_sent_bytes`, `xfer_total_bytes`, `xfer_kb_s`, `xfer_last_kb_s`,
`session_bytes`, `ota_mode`, `ota_running_slot`, `ota_trial`, `fw_version`, `ota_state`.
The set of task columns is fixed from the first reading: a task that appears later is an event.

**File format.** `session_<date>_<time>.csv`, UTF-8 with BOM, CRLF. A new file per recording; an
existing file is never overwritten. The first lines are `# key=value` metadata (firmware, `BENCH INFO`
line, clip, update file name, rate cap, sample rate, baud), then the header row.

- pandas: `pd.read_csv(path, comment='#')`
- Excel opens the file directly and shows the `#` lines as ordinary rows above the header.

## Network card

| Field | Source |
|---|---|
| State pill: **Connected**, **Connecting…**, **Lost**, **Offline** | `WIFI STATUS`, a `WIFI LOST` notice, and the panel's own join attempts. **Lost** also turns the header Wi-Fi pill red and disables everything that needs the network until the board rejoins (the panel rejoins by itself, or use **Reconnect**) |
| Network | The saved profile's name from the credentials file (the password is never read into the display or logged). With a board that was already joined and several profiles, it shows the first |
| IP address, signal bars and dBm, channel, link up-time | `WIFI STATUS`, polled every 2 s while the console is free. While a play holds the console the last values stay on screen and the up-time keeps counting |
| Upload speed | PC-side bytes sent, about every 0.25 s, during pack and update transfers: **live** while sending, then **last transfer** |
| Sent | PC-side total of all pack and update bytes this session |

## Five-minute demo

1. **0:00–0:30** — Show the connected indicators and board display side
   by side. Start **Video + audio + update**. The first run may show pack
   loading before the clip starts.
2. **0:30–1:30** — Follow the frame rate, dropped frames, audio and CPU
   while the upload speed appears on the Network card. Let playback finish to show the summary.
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
results. Both clip sources, both highlights, standalone verification and tamper rejection
are available without the board or demo files. The automated replay tests
also exercise the lite and the product (`ota=install`) installation and
reboot state sequences, `WIFI LOST` and reconnect, and Stop through the
route and through the 404 fallback.
The sample uses `> COMMAND` headers and optional `seconds|record` prefixes
for timed replies. Its `HTTP` sections contain byte counts and result JSON.
The offscreen test exercises both buttons and the dashboard layout
(verify-only, lite and product install, at four window sizes) through Qt. CTest reports it as skipped if its Python cannot import PySide6.
