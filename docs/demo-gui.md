# CC35xx demo panel

From the repository root, start the panel with Python 3.14, PySide6 6.11
and pyserial. The window opens maximized. Close any serial terminal using COM17 first.

```powershell
python -B tools/demo_gui.py
```

The header shows the board connection, Wi-Fi IP, and running version and
slot when the firmware reports them. Press **F11** to toggle full screen.

The window is laid out for 1280x720 and fills any larger window (1366x768,
1536x864, 1920x1080) by scaling text and stretching the cards and charts.
Below 1280x720 the dashboard scrolls instead of clipping. Opening
**Engineering** shrinks the dashboard a little to make room. The charts are
drawn by the panel itself (60 s window, y scale from zero, 30 fps sits on
the top grid line), so only PySide6 and pyserial are needed. Text uses
Segoe UI.

Use **Engineering** to see the console, per-task CPU table, build info and
last update result. **Copy log** copies the console text. The panel uses the
saved credentials file for Wi-Fi and masks the password in the console.

## Settings

The first launch creates `build/demo_gui.json`. Edit it through **Settings**
before sharing the screen, or point the launcher at another JSON file with
`--settings PATH`. Relative asset, update and credential paths are resolved
from the repository root.

| Setting | Default |
|---|---|
| Port | COM17 at 115200 baud |
| Credentials file | `build/wifi-tira.json`, using the [Wi-Fi tool format](wifi.md) |
| Asset pack | `build/demo-real-av.bin`, containing `v_real` and `v_real_audio` |
| Clip and minimum loops | `v_real`, 6 loops. Long updates can extend playback |
| Update | **update 0.2** from `build/o1b2-2.siv` |
| Tampered update | **tampered** from `build/o1b2-3-bad.siv`, flagged tampered |
| Rate cap | 250 decimal KB/s. Use 0 for uncapped |

Put the files in place before connecting. Use the product image with
`CC35_SIV_OTA=1`, FS1 and DEMO1 for both highlights and live fan controls.
The lite SIV image is a separate run for install, trial, accept and rollback.
It reports version and slot through `GET /ota/status`. Product firmware
without that endpoint can show any version included in `BENCH INFO`.

## Controls

| Control | Board commands |
|---|---|
| Connect automatically | `BENCH INFO` (`SYS VERSION` on lite), `WIFI STATUS`, and if needed `WIFI LEAVE` and `WIFI JOIN` via the Wi-Fi helper. Reads `GET /ota/status` when Wi-Fi comes up |
| **Video + audio + update** | `ASSET LIST`. If the clip or audio entry is missing, upload the pack to `POST /pack`, select it with `ASSET SRC psram` and list again. Send `SYS RESET`, `SYS LOG 500`, `LV PAUSE`, and `ASSET PLAY <clip> <loops>`. Start `POST /ota/verify` about one second after the first observed video frames. Send `LV RESUME` when play ends |
| **Video + update** | Same sequence with `ASSET PLAY <clip> <loops> noaudio`. Firmware that rejects silent playback causes the button to be disabled for that connection |
| **Stop** | Cancels the active SIV request. Playback finishes at the scheduled end and the panel sends `LV RESUME` |
| **Fan screen** | `LV RESUME`, `LV SCENE fan`, `LV DEMO live` |
| **Video** | Loads the clip if needed, then sends `LV PAUSE`, `ASSET PLAY <clip> 1` and `LV RESUME` |
| **LVGL demo** | `LV SCENE <name>`. The list comes from `lvgl_demos=` in `BENCH INFO` |
| **Off / Low / Med / High** or slider | `FAN <pct>`. Presets are 0/33/66/100. Drag updates go out at most four times a second, with a final value on release |
| **Verify** / **Send tampered file** | `POST /ota/verify?rate=<cap>` for the selected file or a configured tampered file |
| **Install** / **Reboot** | `POST /ota/install?rate=<cap>` stages the image. **Reboot** sends `POST /ota/reboot` to start its trial |
| **Accept** / **Rollback** | `POST /ota/accept` or `POST /ota/reject`, followed by `POST /ota/reboot`. The panel reconnects over UART, rejoins Wi-Fi if needed and checks the running slot |

The Display and Chip cards use 500 ms telemetry. A dropped frame is a
video presentation gap over 50 ms. The Fan card uses `FAN STATUS` at 4 Hz
while the console is free. Its dashed line shows the target at 4,900 RPM
per 100%. Playback blocks console commands, so the fan reading pauses and
queued commands run when the console returns. Download speed during
transfer is estimated from PC-side bytes sent. The final speed comes from
the board's result.

## Five-minute demo

1. **0:00–0:30** — Show the connected indicators and board display side
   by side. Start **Video + audio + update**. The first run may show pack
   loading before the clip starts.
2. **0:30–1:30** — Follow the frame rate, dropped frames, audio and CPU
   while download speed appears. Let playback finish to show the summary.
   On a clean replay the summary is **150 KB/s · 30.0 fps · 0 dropped · audio OK**.
3. **1:30–2:30** — Run **Video + update**. Compare the CPU chart and show
   **audio off** in the second summary.
4. **2:30–3:30** — Click **Fan screen**, select **Med**, and watch the RPM
   approach its target. Return to **Off**. Show an LVGL demo if the menu
   is available.
5. **3:30–5:00** — Click **Verify**, then **Send tampered file**. Show
   **Authentication passed** followed by the red **Rejected:
   authentication failed (tag)** verdict. For a separate lite-image run,
   click **Install**, **Reboot**, wait for **Trial**, then **Accept** or
   **Rollback**. Check the slot and version after reconnecting.

## Replay

```powershell
python -B tools/demo_gui.py --replay tests/fixtures/demo_gui/showcase.log
```

Replay supplies synthetic UART records, asset pack progress and OTA
results. Both highlights, standalone verification and tamper rejection
are available without the board or demo files. The automated replay test
also exercises the lite installation and reboot state sequence.
The sample uses `> COMMAND` headers and optional `seconds|record` prefixes
for timed replies. Its `HTTP` sections contain byte counts and result JSON.
The offscreen test exercises both buttons and the dashboard layout
through Qt. CTest reports it as skipped if its Python cannot import PySide6.
